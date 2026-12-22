#pragma once

#include "child_process.h"

// ProcessPipe(Command, Args?, WorkingDir?) -- a child process with UTF-8
// stdin/stdout/stderr pipes, held in a job so releasing the object (or
// calling Kill) terminates the whole tree.
class ProcessPipe : public Object
{
	ChildProcess mChild;
	size_t mReadPos = 0; // Text before this has been returned to the script.
	size_t mScanPos = 0; // First newline, or the end of the text already searched for one.

	FResult WaitFor(optl<double> aTimeout, bool (ProcessPipe::*aDone)());
	void ConsumeOutput(size_t aNext);
	bool LineReady();
	bool DataReady();
	bool Exited();

public:
	static Object *sPrototype;
	static ObjectMemberMd sMembers[];
	static int sMemberCount;

	ProcessPipe() { SetBase(sPrototype); }

	FResult __New(StrArg aCommand, ExprTokenType *aArgs, optl<StrArg> aWorkingDir);

	FResult Send(ExprTokenType &aText, optl<double> aTimeout);
	FResult SendLine(ExprTokenType &aText, optl<double> aTimeout);
	FResult ReadLine(optl<double> aTimeout, StrRet &aRetVal);
	FResult Read(optl<double> aTimeout, StrRet &aRetVal);
	FResult ReadStdErr(StrRet &aRetVal);
	FResult Wait(optl<double> aTimeout, int &aRetVal);
	FResult Kill();
	FResult Close();

	FResult get_PID(int &aRetVal) { aRetVal = (int)mChild.Pid(); return OK; }
	FResult get_ExitCode(int &aRetVal);
	FResult get_Running(BOOL &aRetVal) { aRetVal = mChild.Started() && !mChild.HasExited(); return OK; }
	FResult get_AtEOF(BOOL &aRetVal);
};
