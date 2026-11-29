/** \file   coproc.c
 * \brief   co-process fork
 *
 * \author  Andre Fachat <a.fachat@physik.tu-chemnitz.de>
 */

/*
 * This file is part of VICE, the Versatile Commodore Emulator.
 * See README for copyright notice.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program; if not, write to the Free Software
 *  Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA
 *  02111-1307  USA.
 *
 */

/*
 * This is modelled after some examples in Stevens, "Advanced Progamming
 * in the Unix environment", Addison Wesley.
 *
 * It simply opens two uni-directional pipes and forks a process to
 * use the pipes as bidirectional connection for the stdin/out of the
 * child.
 * This, however, implies that the child knows its being piped and _buffers_
 * all stdio. To avoid that one has to open a pseudo terminal device,
 * which is too heavily system dependant to be included here.
 * Instead a wrapper like the program "pty" described in the book mentioned
 * above could be used.
 *
 * Technicalities: It does not store the PID of the forked child but
 * instead it relies on the child being killed when the parent terminates
 * prematurely or the child terminates itself on EOF on stdin.
 *
 * The command string is given to "/bin/sh -c cmdstring" such that
 * the shell can do fileexpansion.
 *
 * We ignore all SIGCHLD and SIGPIPE signals that may occur here by
 * installing an ignoring handler.
 */

/*
    spawns a shell and executes a shell command (which can be a program)
    as a background process

    cmd         command to run

    returns:

    fd_wr       stdin of the child process
    fd_rd       stdout of the child process
    childpid    PID of the child process (to be used with kill_coproc)

    return value: 0:ok, -1:error

*/

/* this code is currently used to spawn sub processes in:
   - gfxoutputdrv/ffmpegexedrv.c
   - printerdrv/output-text.c
   - arch/shared/rs232-unix-dev.c
   - arch/shared/rs232-win32-dev.c
*/

#include "vice.h"

/* #define DEBUG_COPROC */

#ifdef DEBUG_COPROC
#define DBG(x) log_printf  x
#else
#define DBG(x)
#endif

/* TODO: Perhaps implement fork_coproc() on Haiku using Haiku-specific code
 *       instead of relying on the POSIX compatibility layer? */
#if defined(UNIX_COMPILE) || defined(HAIKU_COMPILE)

#include <sys/types.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>

#include "archdep.h"
#include "archdep_usleep.h"
#include "log.h"

#include "coproc.h"

/* On Haiku /bin/sh is symlinked to /boot/system/bin/bash, so the following
 * also works on Haiku:
 */
#define SHELL "/bin/sh"

#ifndef sigset_t
#define sigset_t int
#endif

static struct sigaction ignore;

int fork_coproc(int *fd_wr, int *fd_rd, char *cmd, vice_pid_t *childpid)
{
    int pipe_stdout_fd[2], pipe_stdin_fd[2];
    vice_pid_t pid;

    ignore.sa_handler = SIG_IGN;
    sigemptyset(&ignore.sa_mask);
    ignore.sa_flags = SA_NOCLDSTOP | SA_RESTART;

    sigaction(SIGCHLD, &ignore, NULL);
    sigaction(SIGPIPE, &ignore, NULL);

    *fd_rd = *fd_wr = *childpid = -1;

    if (pipe(pipe_stdout_fd) < 0) {
        log_error(LOG_DEFAULT, "Coproc: Couldn't open pipe!");
        return -1;
    }
    if (pipe(pipe_stdin_fd) < 0) {
        log_error(LOG_DEFAULT, "Coproc: Couldn't open pipe!");
        close(pipe_stdout_fd[0]);
        close(pipe_stdout_fd[1]);
        return -1;
    }

    log_verbose(LOG_DEFAULT, "Coproc: forking process '%s'", cmd);
    if ((pid = fork()) < 0) {
        log_error(LOG_DEFAULT, "Coproc: Couldn't fork()!");
        close(pipe_stdout_fd[0]);
        close(pipe_stdout_fd[1]);
        close(pipe_stdin_fd[0]);
        close(pipe_stdin_fd[1]);
        return -1;
    } else if (pid == 0) {
        /* child */
        close(pipe_stdout_fd[0]);
        if (pipe_stdout_fd[1] != STDOUT_FILENO) {
            dup2(pipe_stdout_fd[1], STDOUT_FILENO);
            close(pipe_stdout_fd[1]);
        }
        close(pipe_stdin_fd[1]);
        if (pipe_stdin_fd[0] != STDIN_FILENO) {
            dup2(pipe_stdin_fd[0], STDIN_FILENO);
            close(pipe_stdin_fd[0]);
        }

        /* Hm, we have to close all other files that are currently
           open now...  */
        execl(SHELL, SHELL, "-c", cmd, NULL);

        archdep_vice_exit(127); /* child dies on error */
    } else {
        /* parent */
        close(pipe_stdout_fd[1]);
        close(pipe_stdin_fd[0]);

        *fd_rd = pipe_stdout_fd[0];
        *fd_wr = pipe_stdin_fd[1];
        *childpid = pid;
        log_message(LOG_DEFAULT, "forked process id is: %d", pid);
    }
    return 0;
}

void kill_coproc(vice_pid_t pid)
{
    log_message(LOG_DEFAULT, "terminating child process id: %d", pid);
    if (kill(pid, SIGKILL) != 0) {
        if (errno == ESRCH) {
            log_debug(LOG_DEFAULT, "child process id %d does not exist anymore.", pid);
        } else {
            log_error(LOG_DEFAULT, "terminating child process id %d failed.", pid);
        }
    }
}

int wait_coproc(vice_pid_t pid, int timeout_ms)
{
    int waited = 0;

    if (pid <= 0) {
        return 0;
    }
    /* SIGCHLD is ignored, so exited children are reaped automatically:
       the pid is gone (ESRCH) once the child has exited. */
    while (kill(pid, 0) == 0 || errno != ESRCH) {
        if (timeout_ms >= 0 && waited >= timeout_ms) {
            return -1;
        }
        archdep_usleep(10000);
        waited += 10;
    }
    return 0;
}

#elif defined(WINDOWS_COMPILE)

#include "archdep.h"
#include "coproc.h"
#include "lib.h"
#include "log.h"

#include <windows.h>
#include <tchar.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>

/* https://docs.microsoft.com/en-us/windows/win32/procthread/creating-a-child-process-with-redirected-input-and-output */

/* Size of the pipe to the child's stdin: room for a few raw video frames, so
   a child that reads in bursts (ffmpeg) does not stall the emulation. */
#define COPROC_STDIN_PIPE_SIZE  (4 * 1024 * 1024)

/* Create a child process that uses the given pipe ends as its stdin and
   stdout/stderr. Only these two handles are inherited (handle list), so the
   child does not keep VICE's other inheritable handles (sockets, files) open. */
static int CreateChildProcess(
    TCHAR *szCmdline,
    HANDLE hChildStd_IN_Rd,
    HANDLE hChildStd_OUT_Wr,
    HANDLE *pid)
{
    PROCESS_INFORMATION piProcInfo;
    STARTUPINFOEX siStartInfo;
    HANDLE inherit[2];
    SIZE_T attr_size = 0;
    LPPROC_THREAD_ATTRIBUTE_LIST attr = NULL;
    BOOL bSuccess = FALSE;

    ZeroMemory(&piProcInfo, sizeof(PROCESS_INFORMATION));
    ZeroMemory(&siStartInfo, sizeof(siStartInfo));
    siStartInfo.StartupInfo.cb = sizeof(siStartInfo);
    siStartInfo.StartupInfo.hStdError = hChildStd_OUT_Wr;
    siStartInfo.StartupInfo.hStdOutput = hChildStd_OUT_Wr;
    siStartInfo.StartupInfo.hStdInput = hChildStd_IN_Rd;
    siStartInfo.StartupInfo.dwFlags |= STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    siStartInfo.StartupInfo.wShowWindow = SW_HIDE;

    inherit[0] = hChildStd_IN_Rd;
    inherit[1] = hChildStd_OUT_Wr;
    InitializeProcThreadAttributeList(NULL, 1, 0, &attr_size);
    attr = lib_malloc(attr_size);
    if (!InitializeProcThreadAttributeList(attr, 1, 0, &attr_size)) {
        lib_free(attr);
        return -1;
    }
    if (!UpdateProcThreadAttribute(attr, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inherit, sizeof(inherit), NULL, NULL)) {
        DeleteProcThreadAttributeList(attr);
        lib_free(attr);
        return -1;
    }
    siStartInfo.lpAttributeList = attr;

    /* Create the child process. The pipe handles must be inherited: without
       that the child got invalid std handles, and nothing written to the
       pipe ever reached it. */
    bSuccess = CreateProcess(NULL,
        szCmdline,     /* command line */
        NULL,          /* process security attributes */
        NULL,          /* primary thread security attributes */
        TRUE,          /* handles are inherited (only those in the list) */
        EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
        NULL,          /* use parent's environment */
        NULL,          /* use parent's current directory */
        &siStartInfo.StartupInfo,
        &piProcInfo);

    DeleteProcThreadAttributeList(attr);
    lib_free(attr);

    /* The child has its own copies now (or failed): close ours, or the
       pipes never report the end of the child. */
    CloseHandle(hChildStd_OUT_Wr);
    CloseHandle(hChildStd_IN_Rd);

    if (!bSuccess) {
        return -1;
    }

    /* Keep the process handle: it is the "pid" for wait_coproc() and
       kill_coproc(), which close it. */
    *pid = piProcInfo.hProcess;
    CloseHandle(piProcInfo.hThread);
    return 0;
}

int fork_coproc(int *fd_wr, int *fd_rd, char *cmd, vice_pid_t *pid)
{
    HANDLE hChildStd_IN_Rd = NULL;
    HANDLE hChildStd_OUT_Wr = NULL;
    HANDLE hChildStd_IN_Wr = NULL;
    HANDLE hChildStd_OUT_Rd = NULL;
    SECURITY_ATTRIBUTES saAttr;
    char *cmdline;

    *fd_wr = *fd_rd = -1;
    *pid = VICE_PID_INVALID;

    /* Set the bInheritHandle flag so pipe handles are inherited.  */
    saAttr.nLength = sizeof(SECURITY_ATTRIBUTES);
    saAttr.bInheritHandle = TRUE;
    saAttr.lpSecurityDescriptor = NULL;

    /* Create a pipe for the child process's STDOUT. */
    if (!CreatePipe(&hChildStd_OUT_Rd, &hChildStd_OUT_Wr, &saAttr, 0)) {
        return -1;
    }

    /* Ensure the read handle to the pipe for STDOUT is not inherited. */
    if (!SetHandleInformation(hChildStd_OUT_Rd, HANDLE_FLAG_INHERIT, 0)) {
        CloseHandle(hChildStd_OUT_Rd);
        CloseHandle(hChildStd_OUT_Wr);
        return -1;
    }

    /* Create a pipe for the child process's STDIN. */
    if (!CreatePipe(&hChildStd_IN_Rd, &hChildStd_IN_Wr, &saAttr, COPROC_STDIN_PIPE_SIZE)) {
        CloseHandle(hChildStd_OUT_Rd);
        CloseHandle(hChildStd_OUT_Wr);
        return -1;
    }

    /* Ensure the write handle to the pipe for STDIN is not inherited. */
    if (!SetHandleInformation(hChildStd_IN_Wr, HANDLE_FLAG_INHERIT, 0)) {
        CloseHandle(hChildStd_OUT_Rd);
        CloseHandle(hChildStd_OUT_Wr);
        CloseHandle(hChildStd_IN_Rd);
        CloseHandle(hChildStd_IN_Wr);
        return -1;
    }

    /* Use a subshell to execute the given cmdline. "/S" with the quotes
       around the command makes cmd.exe run it exactly as given, also when
       it contains quoted paths (otherwise cmd.exe may strip some quotes). */
    cmdline = lib_malloc(strlen(cmd) + 32);
    strcpy(cmdline, "cmd.exe /S /C \"");
    strcat(cmdline, cmd);
    strcat(cmdline, "\"");

    log_verbose(LOG_DEFAULT, "Coproc: starting process '%s'", cmd);

    /* Create the child process. This closes the child's pipe ends. */
    if (CreateChildProcess(cmdline, hChildStd_IN_Rd, hChildStd_OUT_Wr, pid) < 0) {
        log_error(LOG_DEFAULT, "Coproc: CreateProcess failed (error %lu).", (unsigned long)GetLastError());
        lib_free(cmdline);
        CloseHandle(hChildStd_IN_Wr);
        CloseHandle(hChildStd_OUT_Rd);
        return -1;
    }

    lib_free(cmdline);

    /* convert the windows HANDLEs to a regular file handle */
    *fd_wr = _open_osfhandle((intptr_t)hChildStd_IN_Wr, _O_WRONLY | _O_BINARY);
    *fd_rd = _open_osfhandle((intptr_t)hChildStd_OUT_Rd, _O_RDONLY | _O_BINARY);

    return 0;
}

void kill_coproc(vice_pid_t pid)
{
    if (pid == VICE_PID_INVALID) {
        return;
    }
    log_message(LOG_DEFAULT, "terminating child process id: %p", pid);
    if (WaitForSingleObject(pid, 0) != WAIT_OBJECT_0) {
        if (TerminateProcess(pid, 0) == 0) {
            log_error(LOG_DEFAULT, "terminating child process id %p failed.", pid);
        }
    }
    CloseHandle(pid);
}

int wait_coproc(vice_pid_t pid, int timeout_ms)
{
    if (pid == VICE_PID_INVALID) {
        return 0;
    }
    if (WaitForSingleObject(pid, timeout_ms < 0 ? INFINITE : (DWORD)timeout_ms) != WAIT_OBJECT_0) {
        return -1;
    }
    CloseHandle(pid);
    return 0;
}

#else

/* Stub for systems other than Unix, MacOS, Windows or Haiku: */
int fork_coproc(int *fd_wr, int *fd_rd, char *cmd, vice_pid_t *pid)
{
    log_error(LOG_DEFAULT, "FIXME: fork_coproc() not implemented for this system.");
    return -1;
}

void kill_coproc(vice_pid_t pid)
{
    log_error(LOG_DEFAULT, "FIXME: kill_coproc() not implemented for this system.");
}

int wait_coproc(vice_pid_t pid, int timeout_ms)
{
    return 0;
}

#endif
