#include "stdafx.h"
#include "script.h"
#include "globaldata.h"
#include "abi.h"
#include "child_process.h"
#include "console_check.h"
#include "crashlog.h"
#include "json_internal.h"
#include <algorithm>
#include <memory>
#include <set>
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


// ---------------------------------------------------------------------------
// The check command with several files, a folder or a wildcard.
// ---------------------------------------------------------------------------

namespace {

bool HasWildcard(LPCTSTR aPath)
{
	return _tcspbrk(aPath, _T("*?")) && _tcscmp(aPath, _T("*")); // "*" alone is stdin.
}

bool IsFolder(LPCTSTR aPath)
{
	DWORD attributes = GetFileAttributes(aPath);
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

struct CheckJob
{
	std::wstring file;
	ChildResult result;
	bool done = false; // Guarded by CheckRun::lock.
};

struct CheckRun
{
	std::vector<std::unique_ptr<CheckJob>> jobs;
	std::set<std::wstring> seen; // Full paths in lower case, so that overlapping arguments check a file once.
	std::wstring command; // Everything but the file.
	LONG next = 0;
	SRWLOCK lock = SRWLOCK_INIT;
	CONDITION_VARIABLE finished = CONDITION_VARIABLE_INIT;

	void AddFile(const std::wstring &aFile)
	{
		TCHAR full[T_MAX_PATH];
		DWORD length = GetFullPathName(aFile.c_str(), _countof(full), full, nullptr);
		std::wstring key = length && length < _countof(full) ? full : aFile;
		CharLowerBuff(&key[0], (DWORD)key.size());
		if (!seen.insert(key).second)
			return;
		jobs.emplace_back(new CheckJob);
		jobs.back()->file = aFile;
	}

	// Adds the .ahk files that match aPattern, then those in subfolders if aRecurse.  Returns false if
	// there were none.
	bool AddMatches(const std::wstring &aFolder, LPCTSTR aPattern, bool aRecurse)
	{
		std::vector<std::wstring> files, folders;
		WIN32_FIND_DATA found;
		HANDLE search = FindFirstFile((aFolder + aPattern).c_str(), &found);
		if (search == INVALID_HANDLE_VALUE)
			return false;
		do
		{
			std::wstring name = found.cFileName;
			if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			{
				// Tools keep their own files in dot-folders and node_modules.  A junction can lead
				// back to a folder that is already being searched.
				if (aRecurse && name[0] != '.' && _tcsicmp(name.c_str(), _T("node_modules"))
					&& !(found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
					folders.push_back(name);
			}
			// The comparison is needed even for *.ahk, which also matches longer extensions through
			// the short 8.3 names.
			else if (name.size() >= 4 && !_tcsicmp(name.c_str() + name.size() - 4, EXT_AUTOHOTKEY))
				files.push_back(name);
		} while (FindNextFile(search, &found));
		FindClose(search);

		auto by_name = [](const std::wstring &a, const std::wstring &b) { return _tcsicmp(a.c_str(), b.c_str()) < 0; };
		std::sort(files.begin(), files.end(), by_name);
		std::sort(folders.begin(), folders.end(), by_name);
		for (auto &name : files)
			AddFile(aFolder + name);
		bool any = !files.empty();
		for (auto &name : folders)
			any |= AddMatches(aFolder + name + _T("\\"), _T("*"), true);
		return any;
	}

	// Returns false if aPath is a folder or wildcard with no scripts.
	bool AddPath(const std::wstring &aPath)
	{
		if (IsFolder(aPath.c_str()))
		{
			bool ends_in_separator = aPath.back() == '\\' || aPath.back() == '/' || aPath.back() == ':';
			return AddMatches(ends_in_separator ? aPath : aPath + _T("\\"), _T("*"), true);
		}
		if (HasWildcard(aPath.c_str()))
		{
			size_t name = aPath.find_last_of(_T("\\/:"));
			name = name == std::wstring::npos ? 0 : name + 1;
			return AddMatches(aPath.substr(0, name), aPath.c_str() + name, false);
		}
		AddFile(aPath); // If there is no such file, the child reports it as it always has.
		return true;
	}

	void MakeCommand()
	{
		TCHAR exe[T_MAX_PATH]; // Script::Init(), which sets mOurEXE, has not been called.
		GetModuleFileName(nullptr, exe, _countof(exe));
		AppendQuotedArg(command, exe);
		// Text is relayed through this process, which applies the encoding and color it was asked for.
		command += g_script.mDiagJson ? _T(" check --diag=json") : _T(" check /ErrorStdOut=UTF-8");
		if (g_script.mErrorStdOutColor)
			SetEnvironmentVariable(_T("CLICOLOR_FORCE"), _T("1"));
		if (g_script.mCheckStrict)
			command += _T(" --strict");
		if (g_DefaultScriptCodepage != CP_UTF8)
			command += _T(" /CP") + std::to_wstring(g_DefaultScriptCodepage);
		if (g_script.mCmdLineInclude)
		{
			command += _T(" /include");
			AppendQuotedArg(command, g_script.mCmdLineInclude);
		}
		if (g_CrashLogPath)
			AppendQuotedArg(command, (_T("--crashlog=") + std::wstring(g_CrashLogPath)).c_str());
		command += _T(" --");
	}
};

DWORD WINAPI CheckWorker(LPVOID aParam)
{
	auto &run = *(CheckRun *)aParam;
	for (LONG i; (i = InterlockedIncrement(&run.next) - 1) < (LONG)run.jobs.size(); )
	{
		auto &job = *run.jobs[i];
		std::wstring command = run.command;
		AppendQuotedArg(command, job.file.c_str());
		RunChildCapture(command.c_str(), nullptr, 30000, job.result, 8 * 1024 * 1024);
		AcquireSRWLockExclusive(&run.lock);
		job.done = true;
		ReleaseSRWLockExclusive(&run.lock);
		WakeConditionVariable(&run.finished);
	}
	return 0;
}

// Relays what a child printed, without its verdict.  Returns whether the file passed.
bool ReportCheckJob(CheckJob &aJob)
{
	auto &result = aJob.result;
	if (!result.err.empty())
		g_script.PrintErrorStdOut(result.err.c_str(), (int)result.err.size(), _T("**"));
	// "#Warn All, StdOut" is the only other thing that can be here.
	auto &out = result.out;
	size_t last = out.size() < 2 ? std::wstring::npos : out.rfind('\n', out.size() - 2);
	last = last == std::wstring::npos ? 0 : last + 1;
	if (!out.compare(last, 6, _T("CHECK ")) || !out.compare(last, 15, _T("{\"kind\":\"check\"")))
		out.erase(last);
	if (!out.empty())
		g_script.PrintErrorStdOut(out.c_str(), (int)out.size(), _T("*"));

	if (result.started && !result.timed_out && !result.output_limit_exceeded)
	{
		if (result.exit_code == AHK_EXIT_OK)
			return true;
		if (result.exit_code == AHK_EXIT_VALIDATE_ERROR)
			return false;
	}
	TCHAR message[96];
	if (!result.started)
		sntprintf(message, _countof(message), _T("Could not start the engine (Win32 error %u)."), result.last_error);
	else if (result.timed_out)
		_tcscpy(message, _T("The check did not finish within 30 seconds."));
	else if (result.output_limit_exceeded)
		_tcscpy(message, _T("The check printed more than 8 MiB."));
	else
		sntprintf(message, _countof(message), _T("The engine ended with exit code %u (0x%X)."), result.exit_code, result.exit_code);
	g_script.ReportFileError(aJob.file.c_str(), message, AHK_EXIT_VALIDATE_ERROR);
	return false;
}

} // namespace


bool CheckNeedsChildren(const std::vector<LPTSTR> &aPaths)
{
	return aPaths.size() > 1 || aPaths.size() == 1 && (HasWildcard(aPaths[0]) || IsFolder(aPaths[0]));
}


int CheckPaths(const std::vector<LPTSTR> &aPaths)
{
	CheckRun run;
	int failed = 0;
	for (LPTSTR path : aPaths)
		if (!run.AddPath(path))
		{
			// Passing here would hide a mistyped path.
			g_script.ReportFileError(path, _T("No .ahk files found."), AHK_EXIT_VALIDATE_ERROR);
			++failed;
		}
	int total = (int)run.jobs.size() + failed;

	run.MakeCommand();
	SYSTEM_INFO system;
	GetSystemInfo(&system);
	HANDLE workers[16];
	DWORD worker_count = system.dwNumberOfProcessors;
	if (worker_count > _countof(workers))
		worker_count = _countof(workers);
	if (worker_count > run.jobs.size())
		worker_count = (DWORD)run.jobs.size();
	for (DWORD i = 0; i < worker_count; ++i)
		if (  !(workers[i] = CreateThread(nullptr, 0, CheckWorker, &run, 0, nullptr))  )
			worker_count = i; // The others, or the call below, do its share.
	if (!worker_count)
		CheckWorker(&run);

	// Report in the order that the files were found, each as soon as those before it are done.
	for (auto &job : run.jobs)
	{
		AcquireSRWLockExclusive(&run.lock);
		while (!job->done)
			SleepConditionVariableSRW(&run.finished, &run.lock, INFINITE, 0);
		ReleaseSRWLockExclusive(&run.lock);
		if (!ReportCheckJob(*job))
			++failed;
	}
	if (worker_count)
		WaitForMultipleObjects(worker_count, workers, TRUE, INFINITE);
	for (DWORD i = 0; i < worker_count; ++i)
		CloseHandle(workers[i]);

	TCHAR verdict[128];
	int length;
	if (g_script.mDiagJson)
		length = sntprintf(verdict, _countof(verdict), _T("{\"kind\":\"check\",\"status\":\"%s\",\"files\":%d,\"failed\":%d}\n")
			, failed ? _T("fail") : _T("pass"), total, failed);
	else if (failed)
		length = sntprintf(verdict, _countof(verdict), _T("CHECK FAIL (%d of %d)\n"), failed, total);
	else
		length = sntprintf(verdict, _countof(verdict), _T("CHECK PASS (%d file%s)\n"), total, total == 1 ? _T("") : _T("s"));
	g_script.PrintErrorStdOut(verdict, length, _T("*"));
	return failed ? AHK_EXIT_VALIDATE_ERROR : AHK_EXIT_OK;
}
