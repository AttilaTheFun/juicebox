# darlingserver: a microthread that waits while it impersonates another thread (Kqchan's handlers impersonate the
# thread the request is for) waits as that thread's duct-taped thread: the suspend hook suspends the impersonator, but
# the wakeup, for that duct-taped thread, resumed the impersonated thread, which was not suspended, so nothing ran
# and the impersonator waited for ever (with it every program waiting on that kqchan: launchd's, at boot). Rare with
# one worker (a wait there needs a holder suspended across it); a boot of the multi-worker server stalled in it.
# The impersonator that waits is noted on the impersonated thread, and the wakeup goes to it.
import sys
d = sys.argv[1]

def edit(path, check, pairs):
    p = d + path
    s = open(p).read()
    if check in s:
        return
    for old, new in pairs:
        assert s.count(old) == 1, (path, old)
        s = s.replace(old, new, 1)
    open(p, "w").write(s)

edit("/internal-include/darlingserver/thread.hpp", "_impersonatorWaiting", [
    ("		bool _running = false;\n",
     "		bool _running = false;\n		std::shared_ptr<Thread> _impersonatorWaiting; // (juicebox) waits as this thread; its wakeup is for it (under _rwlock)\n"),
])
edit("/src/server.cpp", "_impersonatorWaiting", [
    ("""			if (auto fakeThread = thread->impersonatingThread()) {
				if (thread_context == fakeThread.get()) {
					return dtape_hook_thread_suspend(thread.get(), continuationCallback, continuationContext, unlockMe);""",
     """			if (auto fakeThread = thread->impersonatingThread()) {
				if (thread_context == fakeThread.get()) {
					// (juicebox) the wakeup comes for the impersonated thread (dtape_hook_thread_resume)
					{
						std::unique_lock lock(fakeThread->_rwlock);
						fakeThread->_impersonatorWaiting = thread;
					}
					return dtape_hook_thread_suspend(thread.get(), continuationCallback, continuationContext, unlockMe);"""),
    ("""	static void dtape_hook_thread_resume(void* thread_context) {
		static_cast<DarlingServer::Thread*>(thread_context)->resume();""",
     """	static void dtape_hook_thread_resume(void* thread_context) {
		auto thread = static_cast<DarlingServer::Thread*>(thread_context);
		std::shared_ptr<DarlingServer::Thread> impersonator;
		{
			std::unique_lock lock(thread->_rwlock);
			impersonator = std::move(thread->_impersonatorWaiting);
			thread->_impersonatorWaiting = nullptr;
		}
		if (impersonator) {
			// (juicebox) the wait was the impersonator's, made as this thread
			impersonator->resume();
			return;
		}
		thread->resume();"""),
])
edit("/src/thread.cpp", "_impersonatorWaiting", [
    ("""			std::unique_lock lock(oldThread->_rwlock);
			oldThread->_running = false;
""",
     """			std::unique_lock lock(oldThread->_rwlock);
			oldThread->_impersonatorWaiting = nullptr; // (juicebox) ours, if a wakeup did not take it
			oldThread->_running = false;
"""),
])
print("impwake: in place")
