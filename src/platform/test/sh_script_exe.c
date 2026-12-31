/*
 * sh_script_exe: a Windows test fake's program file. Copied as <name>.exe
 * beside a #!/bin/sh fake named <name>, it runs `sh <name> <args...>` with its
 * own standard handles and exits with the script's status.
 *
 * Why: the tests hand the code under test a stand-in program (a fake
 * sscompile, a fake game server or play client) written as a shell script.
 * POSIX runs a script as a program; CreateProcess does not, so on Windows
 * those tests were skipped. With this beside the script, the code under test
 * starts an ordinary .exe and the fake stays one script for both platforms.
 * `sh` is found on PATH (the tests run under Git Bash's make).
 *
 * Windows only; built by the test recipes that need it.
 */
#include <process.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* One argument quoted the way the C runtime's argv parser reads it back. */
static void
quote(char* out, size_t size, size_t* used, const char* arg)
{
    size_t n = *used;
    int needs = arg[0] == '\0' || strpbrk(arg, " \t\"") != NULL;
    if( !needs )
    {
        n += (size_t)snprintf(out + n, size > n ? size - n : 0, "%s", arg);
        *used = n;
        return;
    }
    if( n < size )
        out[n] = '"';
    n++;
    for( const char* c = arg;; c++ )
    {
        size_t slashes = 0;
        while( *c == '\\' )
        {
            slashes++;
            c++;
        }
        /* Backslashes are literal unless a quote (or the closing quote)
         * follows them: then each is doubled. */
        if( *c == '\0' || *c == '"' )
            slashes = slashes * 2 + (*c == '"');
        for( size_t i = 0; i < slashes; i++, n++ )
            if( n < size )
                out[n] = '\\';
        if( *c == '\0' )
            break;
        if( n < size )
            out[n] = *c;
        n++;
    }
    if( n < size )
        out[n] = '"';
    n++;
    if( n < size )
        out[n] = '\0';
    *used = n;
}

int
main(
    int argc,
    char** argv)
{
    char script[MAX_PATH];
    static char line[32768];
    size_t used = 0;
    size_t length;
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    DWORD status = 1;

    length = GetModuleFileNameA(NULL, script, sizeof(script));
    if( length == 0 || length >= sizeof(script) || length < 4 || _stricmp(script + length - 4, ".exe") != 0 )
    {
        fprintf(stderr, "sh_script_exe: cannot tell my own name\n");
        return 127;
    }
    script[length - 4] = '\0';
    used += (size_t)snprintf(line, sizeof(line), "sh ");
    quote(line, sizeof(line), &used, script);
    for( int i = 1; i < argc; i++ )
    {
        if( used < sizeof(line) )
            line[used] = ' ';
        used++;
        quote(line, sizeof(line), &used, argv[i]);
    }
    if( used >= sizeof(line) )
    {
        fprintf(stderr, "sh_script_exe: the command line is too long\n");
        return 127;
    }
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if( !CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &process) )
    {
        fprintf(stderr, "sh_script_exe: cannot start sh for %s (error %lu): is sh on PATH?\n", script,
                (unsigned long)GetLastError());
        return 127;
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &status);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return (int)status;
}
