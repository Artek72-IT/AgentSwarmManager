#include "TestHooks.h"
#include <QByteArray>
#include <windows.h>

void testCrashPoint(const char *point){
    static const QByteArray wanted=qgetenv("ASM_TEST_CRASH_AT").trimmed();
    if(wanted.isEmpty() || wanted!=point || testDeepSeekUrl().isEmpty())return;
    // TerminateProcess skips destructors, Qt's shutdown and pending writes, like a crash or a power cut.
    ::TerminateProcess(::GetCurrentProcess(),97);
}
