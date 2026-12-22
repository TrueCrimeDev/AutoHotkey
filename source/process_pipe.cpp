#include "stdafx.h"
#include "defines.h"
#include "globaldata.h"
#include "script.h"
#include "application.h"
#include "script_object.h"
#include "script_func_impl.h"
#include "process_pipe.h"
#include <cmath>
#include <new>

ObjectMemberMd ProcessPipe::sMembers[] =
{
	md_member(ProcessPipe, __New, CALL, (In, String, Command), (In_Opt, Variant, Args), (In_Opt, String, WorkingDir)),
	md_member(ProcessPipe, Close, CALL, md_arg_none),
	md_member(ProcessPipe, Kill, CALL, md_arg_none),
	md_member(ProcessPipe, Read, CALL, (In_Opt, Float64, Timeout), (Ret, String, RetVal)),
	md_member(ProcessPipe, ReadLine, CALL, (In_Opt, Float64, Timeout), (Ret, String, RetVal)),
	md_member(ProcessPipe, ReadStdErr, CALL, (Ret, String, RetVal)),
	md_member(ProcessPipe, Send, CALL, (In, Variant, Text), (In_Opt, Float64, Timeout)),
	md_member(ProcessPipe, SendLine, CALL, (In, Variant, Text), (In_Opt, Float64, Timeout)),
	md_member(ProcessPipe, Wait, CALL, (In_Opt, Float64, Timeout), (Ret, Int32, RetVal)),

	md_property_get(ProcessPipe, AtEOF, Bool32),
	md_property_get(ProcessPipe, ExitCode, Int32),
	md_property_get(ProcessPipe, PID, Int32),
	md_property_get(ProcessPipe, Running, Bool32),
};
int ProcessPipe::sMemberCount = _countof(sMembers);

Object *ProcessPipe::sPrototype;


FResult ProcessPipe::__New(StrArg aCommand, ExprTokenType *aArgs, optl<StrArg> aWorkingDir)
{
	if (!*aCommand)
		return FR_E_ARG(0);
	std::wstring cmdline;
	if (!aArgs || aArgs->symbol == SYM_MISSING)
		cmdline = aCommand; // Already a complete command line.
	else if (auto arr = dynamic_cast<Array *>(TokenToObject(*aArgs)))
	{
		AppendQuotedArg(cmdline, aCommand);
		for (Object::index_t k = 0; k < arr->Length(); ++k)
		{
			ExprTokenType item;
			if (!arr->ItemToToken(k, item))
				return FR_E_ARG(1);
			TCHAR num_buf[MAX_NUMBER_SIZE];
			AppendQuotedArg(cmdline, TokenToString(item, num_buf));
		}
	}
	else if (!TokenToObject(*aArgs))
	{
		TCHAR num_buf[MAX_NUMBER_SIZE];
		cmdline = aCommand;
		LPCTSTR extra = TokenToString(*aArgs, num_buf);
		if (*extra)
		{
			cmdline += L' ';
			cmdline += extra; // A raw argument string, appended verbatim.
		}
	}
	else
		return FR_E_ARG(1);
	if (!mChild.Start(cmdline.c_str(), aWorkingDir.value_or_null()))
		return FR_E_WIN32;
	return OK;
}


static void PumpMessagesWhileWriting()
{
	MsgSleep(-1);
}

// Keep finite timeouts representable in Win32 milliseconds. In particular,
// never wrap a large timeout into INFINITE or a small, unrelated duration.
static bool TimeoutMillis(optl<double> aTimeout, DWORD &aMilliseconds)
{
	if (!aTimeout.has_value())
	{
		aMilliseconds = INFINITE;
		return true;
	}
	double seconds = aTimeout.value();
	if (!std::isfinite(seconds) || seconds > (INFINITE - 1) / 1000.0)
		return false;
	aMilliseconds = seconds <= 0 ? 0 : (DWORD)(seconds * 1000);
	return true;
}

static FResult WriteUtf8(ChildProcess &aChild, ExprTokenType &aText, bool aNewline, optl<double> aTimeout)
{
	if (TokenToObject(aText))
		return FParamError(0, &aText, _T("String"));
	DWORD timeout_ms;
	if (!TimeoutMillis(aTimeout, timeout_ms))
		return FR_E_ARG(1);
	TCHAR number[MAX_NUMBER_SIZE];
	size_t len;
	LPCTSTR text = TokenToString(aText, number, &len);
	if (len > INT_MAX)
		return FR_E_ARG(0);
	int bytes = len ? WideCharToMultiByte(CP_UTF8, 0, text, (int)len, nullptr, 0, nullptr, nullptr) : 0;
	if (len && !bytes)
		return FR_E_WIN32(GetLastError());
	std::string u8;
	size_t size = (size_t)bytes + (aNewline ? 1 : 0);
	if (size > u8.max_size())
		return FR_E_OUTOFMEM;
	try
	{
		u8.resize(size);
	}
	catch (const std::bad_alloc &)
	{
		return FR_E_OUTOFMEM;
	}
	if (bytes && !WideCharToMultiByte(CP_UTF8, 0, text, (int)len, &u8[0], bytes, nullptr, nullptr))
		return FR_E_WIN32(GetLastError());
	if (aNewline)
		u8[bytes] = '\n';
	if (u8.empty())
		return OK;
	if (aChild.Write(u8.data(), u8.size(), timeout_ms, PumpMessagesWhileWriting))
		return OK;
	if (GetLastError() == WAIT_TIMEOUT)
		return FError(ERR_TIMEOUT, nullptr, ErrorPrototype::Timeout);
	return FR_E_WIN32;
}

FResult ProcessPipe::Send(ExprTokenType &aText, optl<double> aTimeout)
{
	return WriteUtf8(mChild, aText, false, aTimeout);
}

FResult ProcessPipe::SendLine(ExprTokenType &aText, optl<double> aTimeout)
{
	return WriteUtf8(mChild, aText, true, aTimeout);
}

FResult ProcessPipe::Close()
{
	mChild.CloseStdIn();
	return OK;
}

FResult ProcessPipe::Kill()
{
	mChild.Terminate();
	return OK;
}


bool ProcessPipe::LineReady()
{
	// A long line may span many pumps. Search only newly arrived text, including
	// when a timeout interrupted a previous ReadLine().
	const auto &out = mChild.Out();
	size_t nl = out.find(L'\n', mScanPos);
	mScanPos = nl == std::wstring::npos ? out.size() : nl;
	return nl != std::wstring::npos || mChild.OutEof();
}

bool ProcessPipe::DataReady()
{
	return mReadPos < mChild.Out().size() || mChild.OutEof();
}

bool ProcessPipe::Exited()
{
	return mChild.HasExited();
}

// Pumps the pipes until aDone holds, the timeout (seconds; omitted = forever)
// elapses, or the child is gone. Sleeps via MsgSleep so timers, hotkeys and GUI
// events keep running, like WinWait and InputHook.Wait.
FResult ProcessPipe::WaitFor(optl<double> aTimeout, bool (ProcessPipe::*aDone)())
{
	if (!mChild.Started())
		return FError(_T("The process was not started."));
	DWORD timeout_ms;
	if (!TimeoutMillis(aTimeout, timeout_ms))
		return FR_E_ARG(0);
	if (aDone == &ProcessPipe::LineReady && LineReady())
		return OK;
	ULONGLONG deadline = timeout_ms == INFINITE ? ~0ULL : GetTickCount64() + timeout_ms;
	for (;;)
	{
		bool got = !timeout_ms && aDone == &ProcessPipe::LineReady
			? mChild.PumpAvailable() : mChild.Pump();
		if ((this->*aDone)())
		{
			// Wait() preserves output already queued by the exited process. Its
			// pipe buffers are finite; descendants cannot extend this drain.
			if (aDone == &ProcessPipe::Exited)
				mChild.PumpAvailable();
			return OK;
		}
		if (GetTickCount64() >= deadline)
			return FError(ERR_TIMEOUT, nullptr, ErrorPrototype::Timeout);
		// Check messages even while output is continuously available. The
		// non-sleeping form preserves throughput without starving timers/UI.
		MsgSleep(got ? -1 : 5);
	}
}

void ProcessPipe::ConsumeOutput(size_t aNext)
{
	auto &out = mChild.Out();
	if (aNext == out.size())
	{
		out.clear();
		aNext = 0;
	}
	else if (aNext >= 16384 && aNext >= out.size() - aNext)
	{
		out.erase(0, aNext);
		aNext = 0;
	}
	mReadPos = mScanPos = aNext;
}

static bool CopyPipeText(StrRet &aRetVal, const std::wstring &aText, size_t aStart, size_t aLength)
{
	if (!aRetVal.Copy(aText.c_str() + aStart, aLength))
		return false;
	if (aLength)
		aRetVal.SetLength(aLength);
	return true;
}

FResult ProcessPipe::ReadLine(optl<double> aTimeout, StrRet &aRetVal)
{
	FResult fr = WaitFor(aTimeout, &ProcessPipe::LineReady);
	if (fr != OK)
		return fr;
	const auto &out = mChild.Out();
	size_t len = mScanPos - mReadPos;
	if (len && out[mScanPos - 1] == L'\r')
		--len;
	if (!CopyPipeText(aRetVal, out, mReadPos, len))
		return FR_E_OUTOFMEM;
	ConsumeOutput(mScanPos < out.size() ? mScanPos + 1 : mScanPos);
	return OK;
}

FResult ProcessPipe::Read(optl<double> aTimeout, StrRet &aRetVal)
{
	// Read() returns what is buffered now; Read(t) waits up to t seconds for something.
	if (aTimeout.has_value())
	{
		FResult fr = WaitFor(aTimeout, &ProcessPipe::DataReady);
		if (fr != OK)
			return fr;
	}
	mChild.PumpAvailable();
	const auto &out = mChild.Out();
	if (!CopyPipeText(aRetVal, out, mReadPos, out.size() - mReadPos))
		return FR_E_OUTOFMEM;
	ConsumeOutput(out.size());
	return OK;
}

FResult ProcessPipe::ReadStdErr(StrRet &aRetVal)
{
	mChild.PumpAvailable();
	std::wstring &err = mChild.Err();
	if (!CopyPipeText(aRetVal, err, 0, err.size()))
		return FR_E_OUTOFMEM;
	err.clear();
	return OK;
}

FResult ProcessPipe::Wait(optl<double> aTimeout, int &aRetVal)
{
	FResult fr = WaitFor(aTimeout, &ProcessPipe::Exited);
	if (fr != OK)
		return fr;
	aRetVal = (int)mChild.ExitCode();
	return OK;
}

FResult ProcessPipe::get_ExitCode(int &aRetVal)
{
	aRetVal = mChild.HasExited() ? (int)mChild.ExitCode() : -1;
	return OK;
}

FResult ProcessPipe::get_AtEOF(BOOL &aRetVal)
{
	mChild.Pump();
	aRetVal = mChild.OutEof() && mReadPos == mChild.Out().size();
	return OK;
}
