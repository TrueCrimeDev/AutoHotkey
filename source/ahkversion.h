
#define AHK_NAME "AutoHotkey"
#define T_AHK_NAME _T(AHK_NAME)

#define AHK_VER_MAJOR 2
#define AHK_VER_MINOR 1
#define AHK_VER_ALPHA 41
#define AHK_VER_STRING_(n) #n
#define AHK_VER_STRING(n) AHK_VER_STRING_(n)

#ifndef RAW_AHK_VERSION
	// "+Console" is build metadata, which version comparison ignores. With "-Console"
	// this would sort below the upstream version it is based on.
	#define RAW_AHK_VERSION AHK_VER_STRING(AHK_VER_MAJOR) "." AHK_VER_STRING(AHK_VER_MINOR) "-alpha." AHK_VER_STRING(AHK_VER_ALPHA) "+Console"
#endif
#ifdef RC_INVOKED
	#define AHK_VERSION RAW_AHK_VERSION
	#ifndef AHK_VERSION_N
	#define AHK_VERSION_N AHK_VER_MAJOR,AHK_VER_MINOR,0,AHK_VER_ALPHA
	#endif
#else
	// Use global variables rather than macros so only ahkversion.cpp needs to be recompiled
	// whenever GITDESC changes.
	extern LPSTR AHK_VERSION;
	extern LPTSTR T_AHK_VERSION;
	extern LPTSTR T_AHK_NAME_VERSION;
	extern LPCTSTR T_AHK_BUILD_REVISION;
	extern LPCTSTR T_AHK_BUILD_COMPILER;
	extern LPCTSTR T_AHK_BUILD_ARCH;
#endif
