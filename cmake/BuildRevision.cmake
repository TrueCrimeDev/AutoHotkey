# Writes the source revision that --version reports. CMakeLists.txt runs this on
# every build, because a revision read while configuring goes stale: an edit that
# is not staged leaves .git/index alone, so nothing would run CMake again and the
# engine would name a commit that it was not built from.
#
#   cmake -DGIT=<git> -DSOURCE_DIR=<dir> -DOUTPUT=<header> -P BuildRevision.cmake
#
# The header is rewritten only when the revision changes, so an unchanged tree
# recompiles and relinks nothing.
set(revision "unknown")
if(GIT)
    # Optional locks are off so that a build never blocks a Git command, or changes
    # the index under one.
    execute_process(
        COMMAND "${GIT}" --no-optional-locks describe --always --dirty --abbrev=12 --exclude=*
        WORKING_DIRECTORY "${SOURCE_DIR}"
        OUTPUT_VARIABLE described OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE failed ERROR_QUIET)
    if(NOT failed AND described)
        set(revision "${described}")
    endif()
endif()

set(content "#define AHK_BUILD_REVISION \"${revision}\"\n")
set(previous "")
if(EXISTS "${OUTPUT}")
    file(READ "${OUTPUT}" previous)
endif()
if(NOT content STREQUAL previous)
    file(WRITE "${OUTPUT}" "${content}")
endif()
