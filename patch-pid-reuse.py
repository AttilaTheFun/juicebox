#!/usr/bin/env python3
# darlingserver, when Linux gives a process's PID (or a thread's ID) to another before the server has handled the
# first one's death: it handles that death on the spot and takes the new process for its own.
#
# The server knows a process by its PID in Darling's namespace (processRegistry, registerIfAbsent by NSID) and learns
# of its death from its pidfd, and the entry goes asynchronously after that (notifyDead, then a kernel microthread).
# Linux frees the PID when the parent reaps the process, which can come first; once the namespace's PIDs have wrapped
# it hands the PID out again at once. The new process's first call (its checkin) then found the dead process, failed
# the check that its Linux PID is the recorded one, and was thrown away without an answer: the process waited for
# ever, and its parent in fork_wait_for_child with it (tools/processes/proc-knotes.c stress, with pid_max lowered).
# launchd, whose jobs come and go by the thousand, ended by a trap in _dispatch_kevent_merge then (docs/ui-flake.md).
#
# A caller whose Linux PID differs from the recorded process's, under the same namespace PID, proves that process
# gone: Linux had freed its PID. Its death is handled at once (notifyDead: its listeners get NOTE_EXIT, its threads
# die; a second call to it does nothing), its entry goes, and the caller is registered. A thread entry whose process is
# gone gives way the same way. Both only when Linux says the recorded one is gone (kill/tgkill with signal 0: ESRCH):
# the IDs in a call are the caller's word, and the checks that refused a mismatch kept a process from taking another's.
#   patch-pid-reuse.py <darling checkout>       (run by install.sh before its build)
import sys

D = sys.argv[1]
p = D + "/src/external/darlingserver/src/call.cpp"
s = open(p).read()

if "juicebox: a PID used again" not in s:
    for inc in ("#include <signal.h>\n", "#include <errno.h>\n"):
        if inc not in s:
            s = s.replace("#include <sys/syscall.h>\n", "#include <sys/syscall.h>\n" + inc, 1)
    old = "\t\tprocess = processRegistry().registerIfAbsent(header->pid, [&]() {\n"
    assert s.count(old) == 1, "process registerIfAbsent"
    s = s.replace(old, "\t\tauto newProcess = [&]() {\n", 1)
    old = "\t\t\tServer::sharedInstance().monitorProcess(tmp);\n\t\t\treturn tmp;\n\t\t});\n"
    assert s.count(old) == 1, "process factory end"
    s = s.replace(old,
        "\t\t\tServer::sharedInstance().monitorProcess(tmp);\n\t\t\treturn tmp;\n\t\t};\n"
        "\t\tprocess = processRegistry().registerIfAbsent(header->pid, newProcess);\n\n"
        "\t\t// (juicebox: a PID used again) Linux gave the recorded process's PID to the caller, so that process is gone,\n"
        "\t\t// though its death (its pidfd) has not been handled yet: handle it now, and register the caller in its place.\n"
        "\t\t// (Its checkin was thrown away with no answer otherwise, and it waited for ever.)\n"
        "\t\t// (Only if it is gone in Linux too: the PID in the call is the caller's word, and a process may not take a\n"
        "\t\t// living one's. A zombie still counts as living: Linux gives its PID to no one before it is reaped.)\n"
        "\t\tif (process && process->id() != requestMessage.pid() && kill(process->id(), 0) == -1 && errno == ESRCH) {\n"
        "\t\t\tauto gone = process;\n"
        "\t\t\tcallLog.warning() << \"PID \" << header->pid << \" used again (\" << gone->id() << \", now \" << requestMessage.pid() << \"): the earlier process's death handled now\" << callLog.endLog;\n"
        "\t\t\tgone->notifyDead();\n"
        "\t\t\tprocessRegistry().unregisterEntry(gone);\n"
        "\t\t\tprocess = processRegistry().registerIfAbsent(header->pid, newProcess);\n"
        "\t\t}\n", 1)

    old = "\t\tthread = threadRegistry().registerIfAbsent(header->tid, [&]() {\n"
    assert s.count(old) == 1, "thread registerIfAbsent"
    s = s.replace(old, "\t\tauto newThread = [&]() {\n", 1)
    old = "\t\t\ttmp->setAddress(requestMessage.address());\n\t\t\ttmp->registerWithProcess();\n\t\t\treturn tmp;\n\t\t});\n"
    assert s.count(old) == 1, "thread factory end"
    s = s.replace(old,
        "\t\t\ttmp->setAddress(requestMessage.address());\n\t\t\ttmp->registerWithProcess();\n\t\t\treturn tmp;\n\t\t};\n"
        "\t\tthread = threadRegistry().registerIfAbsent(header->tid, newThread);\n\n"
        "\t\t// (juicebox: a PID used again) the same for a thread's ID: a thread recorded with it that is gone in Linux (its\n"
        "\t\t// process dead, or the thread itself ended before the server handled it) gives way; a living thread of another\n"
        "\t\t// process is refused below, as before (the ID in the call is the caller's word)\n"
        "\t\tif (thread && thread->process() != process) {\n"
        "\t\t\tauto owner = thread->process();\n"
        "\t\t\tif (!owner || owner->isDead() || (syscall(SYS_tgkill, owner->id(), thread->id(), 0) == -1 && errno == ESRCH)) {\n"
        "\t\t\t\tthreadRegistry().unregisterEntry(thread);\n"
        "\t\t\t\tthread = threadRegistry().registerIfAbsent(header->tid, newThread);\n"
        "\t\t\t}\n"
        "\t\t}\n", 1)
    open(p, "w").write(s)

# A call the server throws away leaves its caller waiting for ever; said at warning level, which the server does not
# log by default, it left no trace (the checkins above). An error now.
p = D + "/src/external/darlingserver/src/server.cpp"
s = open(p).read()
old = 'serverLog.warning() << "Dropping message from PID "'
if old in s:
    s = s.replace(old, 'serverLog.error() << "Dropping message from PID "', 1)
    open(p, "w").write(s)
print("patch-pid-reuse.py: applied")
