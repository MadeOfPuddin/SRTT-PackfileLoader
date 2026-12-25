// runner.cpp -- runner <loader.dll> <OfflineMergeTest | OfflineFallbackTest> <game dir> <cache dir> <log> [stand-in adjuster] [wait]
// wait: stays alive afterwards (like a running game) until its standard input is closed; prints "ready" first.
#include <windows.h>
#include <cstdio>
#include <cstring>

int main(int argc, char** argv)
{
    if (argc < 6) return 2;
    if (argc > 6 && strcmp(argv[6], "-") != 0 && !LoadLibraryA(argv[6])) { printf("no adjuster\n"); return 2; }
    HMODULE m = LoadLibraryA(argv[1]);
    auto fn = m ? (void(__cdecl*)(const char*, const char*, const char*))GetProcAddress(m, argv[2]) : nullptr;
    if (!fn) { printf("can't load %s\n", argv[1]); return 2; }
    fn(argv[3], argv[4], argv[5]);
    if (argc > 7) { printf("ready\n"); fflush(stdout); while (getchar() != EOF) {} }
    return 0;
}
