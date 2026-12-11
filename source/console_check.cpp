#include "stdafx.h"
#include "script.h"
#include "globaldata.h"
#include "abi.h"
#include "child_process.h"
#include "json_internal.h"
#include <string>
#include <new>

// Check(Source) -> Object { Ok, Diagnostics, Raw }
// Parse in a child so the host's variables and parser state remain untouched.
// The shared runner owns the process tree and bounds execution/captured output.
// Check mode never executes the script body. Raw combines stderr then stdout;
// records within each stream retain their order. A failure reports one diagnostic,
// built from the first error record (see CheckFindDiagRecord).
namespace { // Check() file-static helpers

static bool CheckWriteTempSource(LPCTSTR aSource, int aLength, LPTSTR aOutPath /*[MAX_PATH+1]*/)
{
	TCHAR tmpDir[MAX_PATH + 1];
	aOutPath[0] = '\0';
	DWORD dirlen = GetTempPath(_countof(tmpDir), tmpDir);
	if (!dirlen || dirlen >= _countof(tmpDir))
		return false;
	if (!GetTempFileName(tmpDir, _T("ahk"), 0, aOutPath))
		return false;
	if (!aLength)
		return true;
	int bytes = WideCharToMultiByte(CP_UTF8, 0, aSource, aLength, nullptr, 0, nullptr, nullptr);
	if (!bytes)
		return false;
	std::string text(bytes, '\0');
	if (WideCharToMultiByte(CP_UTF8, 0, aSource, aLength, &text[0], bytes, nullptr, nullptr) != bytes)
		return false;
	HANDLE hf = CreateFile(aOutPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
		FILE_ATTRIBUTE_TEMPORARY, nullptr);
	if (hf == INVALID_HANDLE_VALUE)
		return false;
	DWORD wrote = 0;
	BOOL ok = WriteFile(hf, text.data(), (DWORD)bytes, &wrote, nullptr);
	CloseHandle(hf);
	return ok && wrote == (DWORD)bytes;
}

static void CheckRunSelf(LPCTSTR aSelfExe, LPCTSTR aScriptPath, ChildResult &aResult)
{
	std::wstring command;
	AppendQuotedArg(command, aSelfExe);
	// /script also selects the interpreter when the host has an embedded script.
	command += L" /script /Headless /Diag=json /Check --";
	AppendQuotedArg(command, aScriptPath);
	RunChildCapture(command.c_str(), nullptr, 30000, aResult, 8 * 1024 * 1024);
}

struct CheckTempSource
{
	TCHAR path[MAX_PATH + 1] = {};
	~CheckTempSource() { if (*path) DeleteFile(path); }
};

struct CheckRecord
{
	LPCTSTR begin, end;

	explicit CheckRecord(LPCTSTR aText) : begin(aText), end(_tcschr(aText, '\n'))
	{
		if (!end)
			end = begin + _tcslen(begin);
	}

	LPCTSTR Field(LPCTSTR aKey) const
	{
		LPCTSTR pos = _tcsstr(begin, aKey);
		return pos && pos < end ? pos + _tcslen(aKey) : nullptr;
	}

	__int64 Number(LPCTSTR aKey, __int64 aDefault = 0) const
	{
		LPCTSTR start = Field(aKey);
		if (!start || start >= end)
			return aDefault;
		LPTSTR next;
		__int64 n = _tcstoi64(start, &next, 10);
		return next != start && next <= end ? n : aDefault;
	}

	bool SetText(Object *aObject, LPTSTR aName, LPCTSTR aKey, LPCTSTR aDefault = _T("")) const
	{
		LPCTSTR value = Field(aKey);
		ahk_json_internal::JsonBuf decoded;
		if (!value || !ahk_json_internal::ReadJsonString(value, end - value, decoded))
			return !decoded.failed && aObject->SetOwnProp(aName, aDefault);
		decoded.Terminate();
		if (decoded.failed)
			return false;
		ExprTokenType text(decoded.data, decoded.len);
		return aObject->SetOwnProp(aName, text);
	}
};

static Object *CheckBuildDiag(LPCTSTR aJson, DWORD aExitCode)
{
	Object *d = Object::Create();
	if (!d)
		return nullptr;
	CheckRecord record(aJson);
	if (record.SetText(d, _T("Severity"), _T("\"severity\":"), _T("error"))
		&& record.SetText(d, _T("Type"), _T("\"type\":"), _T("Error"))
		&& d->SetOwnProp(_T("Code"), record.Number(_T("\"code\":"), aExitCode))
		&& record.SetText(d, _T("Message"), _T("\"message\":"))
		&& record.SetText(d, _T("Extra"), _T("\"extra\":"))
		&& record.SetText(d, _T("File"), _T("\"file\":"))
		&& d->SetOwnProp(_T("Line"), record.Number(_T("\"line\":")))
		&& d->SetOwnProp(_T("Column"), record.Number(_T("\"column\":"))))
		return d;
	d->Release();
	return nullptr;
}

static Object *CheckSyntheticDiag(LPCTSTR aMessage, __int64 aLine = 0, __int64 aColumn = 0)
{
	Object *d = Object::Create();
	if (!d)
		return nullptr;
	if (d->SetOwnProp(_T("Severity"), _T("error"))
		&& d->SetOwnProp(_T("Type"), aLine ? _T("SyntaxError") : _T("Error"))
		&& d->SetOwnProp(_T("Code"), (__int64)(aLine ? AHK_EXIT_VALIDATE_ERROR : 0))
		&& d->SetOwnProp(_T("Message"), aMessage)
		&& d->SetOwnProp(_T("Extra"), _T(""))
		&& d->SetOwnProp(_T("File"), _T(""))
		&& d->SetOwnProp(_T("Line"), aLine)
		&& d->SetOwnProp(_T("Column"), aColumn))
		return d;
	d->Release();
	return nullptr;
}

static Object *CheckNulDiag(LPCTSTR aStart, LPCTSTR aNul)
{
	__int64 line = 1;
	LPCTSTR lineStart = aStart;
	for (LPCTSTR p = aStart; p != aNul; ++p)
	{
		if (*p == '\r' || *p == '\n')
		{
			if (*p == '\r' && p[1] == '\n')
				++p;
			++line;
			lineStart = p + 1;
		}
	}
	return CheckSyntheticDiag(_T("Check: source contains an embedded NUL (U+0000)."), line, aNul - lineStart + 1);
}

// The record to report: the first error-class one ("error" or "critical"), else the
// first of any severity, so a load-time warning printed before the failure (such as
// VarUnset) cannot stand in for it. Each record is one line, and escaped values
// cannot contain either needle, so a record's own severity precedes its newline.
static LPCTSTR CheckFindDiagRecord(LPCTSTR aCaptured)
{
	static const TCHAR kKind[] = _T("\"kind\":\"diagnostic\"");
	LPCTSTR first = _tcsstr(aCaptured, kKind);
	for (LPCTSTR record = first; record; record = _tcsstr(record + 1, kKind))
	{
		LPCTSTR severity = CheckRecord(record).Field(_T("\"severity\":"));
		if (severity && (!_tcsncmp(severity, _T("\"error\""), 7) || !_tcsncmp(severity, _T("\"critical\""), 10)))
			return record;
	}
	return first;
}

static bool CheckAppendDiag(Array *aDiags, Object *d)
{
	if (!d)
		return false;
	ExprTokenType t(d);
	bool ok = aDiags->Append(t);
	d->Release();
	return ok;
}

} // namespace (Check helpers)

bif_impl FResult Check(ExprTokenType &aSource, IObject *&aRetVal)
{
	if (TokenToObject(aSource))
		return FParamError(0, &aSource, _T("String"));
	TCHAR number[MAX_NUMBER_SIZE];
	size_t length;
	LPCTSTR text = TokenToString(aSource, number, &length);
	LPCTSTR nul = wmemchr(text, L'\0', length);
	ChildResult child;
	std::wstring raw;
	if (!nul)
	{
		TCHAR self[MAX_PATH];
		DWORD sn = GetModuleFileName(NULL, self, MAX_PATH);
		if (sn == 0 || sn >= (DWORD)MAX_PATH)
			return FR_E_WIN32(GetLastError());
		CheckTempSource source;
		try
		{
			if (length > INT_MAX || !CheckWriteTempSource(text, (int)length, source.path))
				return FError(_T("Check: could not create or write the temporary script file."));
			CheckRunSelf(self, source.path, child);
			raw.swap(child.err);
			raw += child.out;
		}
		catch (const std::bad_alloc &)
		{
			return FR_E_OUTOFMEM;
		}
	}
	Object *result = Object::Create();
	if (!result)
		return FR_E_OUTOFMEM;
	Array *diags = Array::Create();
	if (!diags)
	{
		result->Release();
		return FR_E_OUTOFMEM;
	}
	bool isOk = !nul && child.started && !child.timed_out && !child.output_limit_exceeded
		&& child.exit_code == AHK_EXIT_OK;
	bool stored = result->SetOwnProp(_T("Ok"), (__int64)isOk)
		&& result->SetOwnProp(_T("Raw"), raw.c_str());
	if (stored && !isOk)
	{
		Object *diagnostic;
		if (nul)
			diagnostic = CheckNulDiag(text, nul);
		else if (!child.started)
			diagnostic = CheckSyntheticDiag(_T("Check: failed to spawn the validator child process."));
		else if (child.timed_out)
			diagnostic = CheckSyntheticDiag(_T("Check: validator exceeded the 30-second timeout."));
		else if (child.output_limit_exceeded)
			diagnostic = CheckSyntheticDiag(_T("Check: validator exceeded the 8 MiB output limit."));
		else if (LPCTSTR record = CheckFindDiagRecord(raw.c_str()))
			diagnostic = CheckBuildDiag(record, child.exit_code);
		else
		{
			TCHAR message[128];
			sntprintf(message, _countof(message),
				_T("Check: validator exited with code %u and no diagnostic output."),
				(unsigned)child.exit_code);
			diagnostic = CheckSyntheticDiag(message);
		}
		stored = CheckAppendDiag(diags, diagnostic);
	}
	stored = stored && result->SetOwnProp(_T("Diagnostics"), diags);
	diags->Release();
	if (!stored)
	{
		result->Release();
		return FR_E_OUTOFMEM;
	}
	aRetVal = result;
	return OK;
}
