#!/usr/bin/env python3
# darlingserver: no call of a guest's ends the server. An audit of what a guest (a process of the container) can reach
# found ways to a throw no one catches, an assert, or the server's own memory (docs/guest-safety.md lists them all,
# with what is fixed here and what isn't yet). Found while running Apple's crash reporter (patch-crash.py), whose work
# reaches many of them, but each is open to any guest.
#   patch-guest-safety.py <darling checkout>       (run by install.sh before its build, after patch-crash.py)
import sys

import patchedit

D = sys.argv[1]
DS = D + "/src/external/darlingserver"


# (patchedit.py: done when the new text is there; an earlier version of it is brought up to this one; a version of it
# that the edit does not list, found by its marker, fails)
def edit(path, old, new, marker, earlier=(), count=1):
    patchedit.edit(path, old, new, earlier=earlier, marker=marker, count=count)


THREAD = DS + "/src/thread.cpp"
SERVER = DS + "/src/server.cpp"
CALL = DS + "/src/call.cpp"
TASK = DS + "/duct-tape/src/task.c"
PROC = DS + "/duct-tape/src/processor.c"
MEM = DS + "/duct-tape/src/memory.c"

# G1. A call that throws: nothing caught it on the way back to its microthread's top, so std::terminate ended the
# server. Now the call's process is ended (SIGKILL) and said in the log: the server goes on. (The reply can't be made
# up: each call's has its own shape, and one may already have been sent.)
edit(THREAD, "void DarlingServer::Thread::microthreadWorker() {\n",
     "// (juicebox: guest safety) a call of this thread's threw: its process is ended, not the server (patch-guest-safety.py)\n"
     "static void juiceboxCallThrew(DarlingServer::Thread* self, const char* what) {\n"
     "\tauto process = self->process();\n"
     "\tthreadLog.error() << *self << \": a call threw (\" << what << \"); its process is ended, not the server\" << threadLog.endLog;\n"
     "\tif (process && process != DarlingServer::Process::kernelProcess()) {\n"
     "\t\tkill(process->id(), SIGKILL);\n\t}\n"
     "};\n\n"
     "void DarlingServer::Thread::microthreadWorker() {\n",
     "static void juiceboxCallThrew(")
edit(THREAD, "\tself->_activeCall->processCall();\n",
     "\ttry { // (juicebox: guest safety) see juiceboxCallThrew\n"
     "\t\tself->_activeCall->processCall();\n"
     "\t} catch (const std::exception& e) {\n\t\tjuiceboxCallThrew(self, e.what());\n"
     "\t} catch (...) {\n\t\tjuiceboxCallThrew(self, \"(not a std::exception)\");\n\t}\n",
     "try { // (juicebox: guest safety) see juiceboxCallThrew")

# G1, the main loop: a monitor's callback (a guest's kqchan socket: a short message, an unknown number, a thread that
# has gone) and a thread's work threw out of Server::start(). Now the monitor is dropped, or the thread's process
# ended, and either is said.
edit(SERVER,
     "\t\t\t\taliveMonitor->_callback(aliveMonitor, static_cast<Monitor::Event>(event->events & (EPOLLIN | EPOLLOUT | EPOLLERR | EPOLLHUP | EPOLLRDHUP)));\n",
     "\t\t\t\ttry { // (juicebox: guest safety; patch-guest-safety.py) a monitor that throws is dropped, not the server\n"
     "\t\t\t\t\taliveMonitor->_callback(aliveMonitor, static_cast<Monitor::Event>(event->events & (EPOLLIN | EPOLLOUT | EPOLLERR | EPOLLHUP | EPOLLRDHUP)));\n"
     "\t\t\t\t} catch (const std::exception& e) {\n"
     "\t\t\t\t\tserverLog.error() << \"a monitor's callback threw (\" << e.what() << \"); the monitor is dropped\" << serverLog.endLog;\n"
     "\t\t\t\t\tremoveMonitor(aliveMonitor);\n"
     "\t\t\t\t} catch (...) {\n"
     "\t\t\t\t\tserverLog.error() << \"a monitor's callback threw; the monitor is dropped\" << serverLog.endLog;\n"
     "\t\t\t\t\tremoveMonitor(aliveMonitor);\n\t\t\t\t}\n",
     "a monitor that throws is dropped, not the server")
edit(SERVER, "void DarlingServer::Server::_worker(std::shared_ptr<Thread> thread) {\n\tthread->doWork();\n};\n",
     "void DarlingServer::Server::_worker(std::shared_ptr<Thread> thread) {\n"
     "\ttry { // (juicebox: guest safety; patch-guest-safety.py) a thread whose work throws ends its process, not the server\n"
     "\t\tthread->doWork();\n"
     "\t} catch (const std::exception& e) {\n"
     "\t\tauto process = thread->process();\n"
     "\t\tserverLog.error() << *thread << \": its work threw (\" << e.what() << \"); its process is ended\" << serverLog.endLog;\n"
     "\t\tif (process && process != Process::kernelProcess()) {\n\t\t\tkill(process->id(), SIGKILL);\n\t\t}\n"
     "\t}\n};\n",
     "a thread whose work throws ends its process, not the server")

# 1. task_for_pid(0) gave a guest (root's always) the kernel task's control port, and with it the server's own
# memory: kernel_map reads, writes and unmaps go to the server's address space. XNU gives no one the kernel task.
edit(TASK, "\tlooked_up_task = dtape_hooks->task_lookup(pid, true, true);\n\tif (!looked_up_task) {\n\t\tgoto out;\n\t}\n\n\tswitch (flavor) {\n",
     "\t// (juicebox: guest safety; patch-guest-safety.py) never the kernel task (pid 0): its map is the server's memory\n"
     "\tif (pid == 0) {\n\t\tgoto out;\n\t}\n\n"
     "\tlooked_up_task = dtape_hooks->task_lookup(pid, true, true);\n\tif (!looked_up_task) {\n\t\tgoto out;\n\t}\n\n\tswitch (flavor) {\n",
     "never the kernel task (pid 0): its map is the server's memory")
edit(PROC,
     "\t\tif (dtape_hooks->task_port_allowed(dtape_task_for_xnu_task(current_task())->context, tasks[i]->context, hook_flavor)) {\n",
     "\t\t// (juicebox: guest safety; patch-guest-safety.py) never the kernel task, as task_for_pid\n"
     "\t\tif (&tasks[i]->xnu_task != kernel_task && dtape_hooks->task_port_allowed(dtape_task_for_xnu_task(current_task())->context, tasks[i]->context, hook_flavor)) {\n",
     "never the kernel task, as task_for_pid")

# 5. InterruptExit with no interrupt entered: top() and pop() of an empty stack (and no thread: a null one).
edit(CALL, "void DarlingServer::Call::InterruptExit::processCall() {\n\tauto thread = _thread.lock();\n\n",
     "void DarlingServer::Call::InterruptExit::processCall() {\n\tauto thread = _thread.lock();\n\n"
     "\t// (juicebox: guest safety; patch-guest-safety.py) an exit with no interrupt entered: refused\n"
     "\tif (!thread) {\n\t\treturn;\n\t}\n"
     "\tbool none;\n\t{\n\t\tstd::unique_lock lock(thread->_rwlock);\n\t\tnone = thread->_interrupts.empty();\n\t}\n"
     "\tif (none) {\n"
     "\t\tcallLog.error() << *thread << \": interrupt exit with no interrupt entered; refused\" << callLog.endLog;\n"
     "\t\t_sendReply(-EINVAL);\n\t\treturn;\n\t}\n\n",
     "an exit with no interrupt entered: refused")

# 3, 4, 11. A pending signal set, or a signal processed, with no interrupt entered: a throw, or top() of an empty
# stack. Now nothing is pending, and Sigprocess answers EINVAL.
edit(THREAD, "\t\tthrow std::runtime_error(\"Can't set pending signal with no active interrupts\");\n",
     "\t\t// (juicebox: guest safety; patch-guest-safety.py) it threw, and ended the server: nothing is pending\n"
     "\t\tthreadLog.warning() << *this << \": a pending signal with no active interrupt; dropped\" << threadLog.endLog;\n"
     "\t\treturn 0;\n",
     "a pending signal with no active interrupt; dropped")
edit(THREAD, "\t\tstd::unique_lock lock(_rwlock);\n\t\t_interrupts.top().signal = 0;\n\t\t_processingSignal = true;\n",
     "\t\tstd::unique_lock lock(_rwlock);\n"
     "\t\tif (_interrupts.empty()) { // (juicebox: guest safety; patch-guest-safety.py) a signal outside an interrupt\n"
     "\t\t\tthrow std::system_error(EINVAL, std::generic_category());\n\t\t}\n"
     "\t\t_interrupts.top().signal = 0;\n\t\t_processingSignal = true;\n",
     "a signal outside an interrupt")

# 7. mach_vm_region on a dead task's port (ReportCrash walking a crashed process, a debugger an exited one): the hook
# let getNextRegion's ESRCH throw through C code. Now no region.
edit(SERVER,
     "\tstatic uintptr_t dtape_hook_task_get_next_region(void* task_context, uintptr_t address) {\n"
     "\t\treturn static_cast<DarlingServer::Process*>(task_context)->getNextRegion(address);\n\t};\n",
     "\tstatic uintptr_t dtape_hook_task_get_next_region(void* task_context, uintptr_t address) {\n"
     "\t\ttry { // (juicebox: guest safety; patch-guest-safety.py) a dead process has no regions; it threw through C\n"
     "\t\t\treturn static_cast<DarlingServer::Process*>(task_context)->getNextRegion(address);\n"
     "\t\t} catch (...) {\n\t\t\treturn 0;\n\t\t}\n\t};\n",
     "a dead process has no regions; it threw through C")

# 9. A copy in from a task whose size wraps the buffer's allocation (sizeof + len), or whose range wraps.
edit(MEM, "\tkern_return_t kr;\n\n\t// x86Sim: a large copy from a task",
     "\tkern_return_t kr;\n\n"
     "\t// (juicebox: guest safety; patch-guest-safety.py) a size that wraps the allocation or the range\n"
     "\tif (len > SIZE_MAX - sizeof(struct vm_map_copy) || src_addr + len < src_addr) {\n"
     "\t\treturn KERN_INVALID_ARGUMENT;\n\t}\n\n"
     "\t// x86Sim: a large copy from a task",
     "a size that wraps the allocation or the range")

# 10. Shared message queues (mach_sq.c, sq/mach-sq.c): their region is memory the task can write at any time, and the
# server reads it as hostile (docs/guest-safety.md, "mach_sq.c"). Two loops were bounded by the task's own writes:
SQ = DS + "/sq/mach-sq.c"
MSQ = DS + "/duct-tape/src/mach_sq.c"
# - the next set stamp went round again whenever the shared counter came to 0, which a task's own stores to the counter
#   could make happen again and again, the server holding the region's lock (dtape_sq_pset_add()): 0 now gives 1
edit(SQ, "\tfor (;;)\n\t{\n\t\tuint32_t s = __atomic_add_fetch(&v->q->stamp, 1, __ATOMIC_RELAXED);\n\t\tif (s != 0)\n"
     "\t\t\treturn s;\n\t}\n",
     "\t// (juicebox: guest safety; patch-guest-safety.py) not again until it is not 0: the task can write the counter\n"
     "\tuint32_t s = __atomic_add_fetch(&v->q->stamp, 1, __ATOMIC_RELAXED);\n\treturn s != 0 ? s : 1;\n",
     "the task can write the counter")
# - a receive on a set tried its selection up to 64 times, and each may walk every member's queue (511 of them, 1280
#   nodes each): a task can make every walk a retry. After a few retries the set leaves the mode, as when it is empty,
#   and the receive goes on as XNU's own.
edit(MSQ, "#define SQ_ATTEMPTS 64\n",
     "#define SQ_ATTEMPTS 64\n"
     "// (juicebox: guest safety; patch-guest-safety.py) a set's selections that come back to be tried again, before the set\n"
     "// leaves the mode: each may walk every member's queue\n"
     "#define SQ_SET_RETRIES 4\n",
     "#define SQ_SET_RETRIES ")
edit(MSQ, "\tfor (uint32_t attempt = 0; attempt < SQ_ATTEMPTS; attempt++) {\n\t\tdsq_set_pick_t pick;\n",
     "\tuint32_t retries = 0; // (juicebox: guest safety)\n"
     "\tfor (uint32_t attempt = 0; attempt < SQ_ATTEMPTS; attempt++) {\n\t\tdsq_set_pick_t pick;\n",
     "uint32_t retries = 0; // (juicebox: guest safety)")
edit(MSQ, "\t\tresult = dsq_set_select(&region->view, pslot->index, DSQ_EPOCH_ANY, &pick);\n\t\tif (result == DSQ_RETRY) {\n"
     "\t\t\tdsq_set_exit(&region->view, pslot->index);\n\t\t\tcontinue;\n\t\t}\n",
     "\t\tresult = dsq_set_select(&region->view, pslot->index, DSQ_EPOCH_ANY, &pick);\n\t\tif (result == DSQ_RETRY) {\n"
     "\t\t\tdsq_set_exit(&region->view, pslot->index);\n"
     "\t\t\tif (++retries >= SQ_SET_RETRIES) {\n\t\t\t\tgoto leave;\n\t\t\t}\n\t\t\tcontinue;\n\t\t}\n",
     "if (++retries >= SQ_SET_RETRIES)")

# 11. The debug lists (a process's ports, a port set's members, the processes): each entry was written into a fresh
# pipe before the reply that hands the reader its end, so a list longer than the pipe's 64 KB (a process with a few
# thousand ports; any process may ask, of any process) blocked the server's thread for good. Three of them never
# closed the pipe's writing end either. Now a memory file, which a write never blocks on, rewound for the reader.
CALL = DS + "/src/call.cpp"
edit(CALL, "void DarlingServer::Call::DebugListProcesses::processCall() {\n",
     "// (juicebox: guest safety; patch-guest-safety.py) where a debug list is written before it is sent: a memory file (a\n"
     "// pipe's write blocked once it was full, the reader having nothing yet); [1] writes, [0] goes to the reader\n"
     "static int juiceboxDebugList(int ends[2]) {\n"
     "\tends[0] = memfd_create(\"dserver-debug-list\", MFD_CLOEXEC);\n"
     "\tends[1] = ends[0] >= 0 ? dup(ends[0]) : -1;\n"
     "\treturn ends[1] >= 0 ? 0 : -errno;\n"
     "}\n\n"
     "static void juiceboxDebugListDone(int ends[2]) {\n"
     "\tif (ends[1] >= 0)\n\t\tclose(ends[1]);\n"
     "\tends[1] = -1;\n"
     "\tif (ends[0] >= 0)\n\t\tlseek(ends[0], 0, SEEK_SET);\n"
     "}\n\n"
     "void DarlingServer::Call::DebugListProcesses::processCall() {\n",
     "static int juiceboxDebugList(int ends[2]) {")
edit(CALL, "\tcode = pipe(pipes);\n\tif (code == 0) {\n\t\tfor (const auto& process",
     "\tcode = juiceboxDebugList(pipes);\n\tif (code == 0) {\n\t\tfor (const auto& process",
     "\tcode = juiceboxDebugList(pipes);\n\tif (code == 0) {\n\t\tfor (const auto& process")
edit(CALL, "\t\t\twrite(pipes[1], &debugProcess, sizeof(debugProcess));\n\t\t}\n\n\t\tclose(pipes[1]);\n\t}\n\n"
     "\t_sendReply(code, processes.size(), pipes[0]);\n",
     "\t\t\twrite(pipes[1], &debugProcess, sizeof(debugProcess));\n\t\t}\n\t}\n\n"
     "\tjuiceboxDebugListDone(pipes);\n\t_sendReply(code, processes.size(), pipes[0]);\n",
     "\tjuiceboxDebugListDone(pipes);\n\t_sendReply(code, processes.size(), pipes[0]);\n")
edit(CALL, "\t\tcode = pipe(pipes);\n", "\t\tcode = juiceboxDebugList(pipes);\n", "\t\tcode = juiceboxDebugList(pipes);\n",
     count=3)
edit(CALL, "\t_sendReply(code, portCount, pipes[0]);\n", "\tjuiceboxDebugListDone(pipes);\n\t_sendReply(code, portCount, pipes[0]);\n",
     "\tjuiceboxDebugListDone(pipes);\n\t_sendReply(code, portCount, pipes[0]);\n", count=3)

# 12. Work the kernel runs on its own (kernelAsync: timers' callouts, the calls of no thread such as the debug lists):
# a throw in it had no catch on the way up, so std::terminate ended the server. Now it is said, and the work dropped.
THREADCPP = DS + "/src/thread.cpp"
edit(THREADCPP, "\t\t// perform the work\n\t\tfunc();\n",
     "\t\t// perform the work\n"
     "\t\ttry { // (juicebox: guest safety; patch-guest-safety.py) a throw ended the server\n\t\t\tfunc();\n"
     "\t\t} catch (const std::exception& e) {\n"
     "\t\t\tthreadLog.error() << \"kernel work threw (\" << e.what() << \"); dropped, not the server\" << threadLog.endLog;\n"
     "\t\t} catch (...) {\n"
     "\t\t\tthreadLog.error() << \"kernel work threw; dropped, not the server\" << threadLog.endLog;\n\t\t}\n",
     "kernel work threw (")

# 13. (docs/guest-safety.md #10) A thread whose interrupted call was resumed (an interrupt's call made a syscall-return
# into it) and blocked again with a continuation, getting another interrupt or call meanwhile: doWork threw "both a
# pending call and a pending continuation", or after it "Need to schedule interrupt for processing, but thread has
# pending call". Server::_worker caught it, but doWork holds the thread's _rwlock there by hand (it may keep no locals
# with destructors), so the lock stayed held: the next look at the thread hung, or threw through C. Now the pending
# call waits with the interrupts, as setPendingCall queues one, and the interrupts wait for a pending call.
edit(THREADCPP,
     "\t\t\tif (_pendingCallOverride) {\n"
     "\t\t\t\tthrow std::runtime_error(\"Thread has both a pending call and a pending continuation\");\n\t\t\t}\n",
     "\t\t\tif (_pendingCallOverride) {\n"
     "\t\t\t\t// (juicebox: guest safety; patch-guest-safety.py) an interrupted call resumed and blocked again: the new\n"
     "\t\t\t\t// call waits its turn with the interrupts (a throw here left _rwlock held)\n"
     "\t\t\t\tmicrothreadLog.warning() << _tid << \"(\" << _nstid << \"): pending call \" << static_cast<int>(_pendingCall->number()) << \" while a resumed interrupted call waits: queued\" << microthreadLog.endLog;\n"
     "\t\t\t\t_pendingInterrupts.push(std::exchange(_pendingCall, nullptr));\n"
     "\t\t\t}\n\t\t\telse {\n",
     "while a resumed interrupted call waits: queued")
edit(THREADCPP,
     "\t\t\tmicrothreadLog.error() << _tid << \"(\" << _nstid << \"): pending call \" << static_cast<int>(_pendingCall->number()) << \" and a pending continuation: continuation dropped\" << microthreadLog.endLog;\n"
     "\t\t\t_continuationCallback = nullptr;\n\t\t}\n",
     "\t\t\tmicrothreadLog.error() << _tid << \"(\" << _nstid << \"): pending call \" << static_cast<int>(_pendingCall->number()) << \" and a pending continuation: continuation dropped\" << microthreadLog.endLog;\n"
     "\t\t\t_continuationCallback = nullptr;\n\t\t\t}\n\t\t}\n",
     "\t\t\t_continuationCallback = nullptr;\n\t\t\t}\n\t\t}\n")
edit(THREADCPP,
     "\t\tif (!_terminating && !_dead && !_pendingInterrupts.empty()) {\n"
     "\t\t\tif (_pendingCall) {\n"
     "\t\t\t\tthrow std::runtime_error(\"Need to schedule interrupt for processing, but thread has pending call\");\n\t\t\t}\n\n",
     "\t\tif (!_terminating && !_dead && !_pendingInterrupts.empty() && _pendingCall) {\n"
     "\t\t\t// (juicebox: guest safety; patch-guest-safety.py) a call is pending: the interrupts wait for it (they are\n"
     "\t\t\t// taken when it is done, here again); a throw here left _rwlock held\n"
     "\t\t\tif (!_pendingCallOverride)\n"
     "\t\t\t\tServer::sharedInstance().scheduleThread(shared_from_this());\n"
     "\t\t}\n"
     "\t\telse if (!_terminating && !_dead && !_pendingInterrupts.empty()) {\n",
     "the interrupts wait for it (they are")

print("patch-guest-safety.py: applied")
