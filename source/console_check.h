#pragma once
#include <vector>

// The check command, given more than one script: several files, a folder or a wildcard.
// An engine process can load only one script, so each file is checked by a child process.
bool CheckNeedsChildren(const std::vector<LPTSTR> &aPaths);
int CheckPaths(const std::vector<LPTSTR> &aPaths); // Prints the results and returns the exit code.
