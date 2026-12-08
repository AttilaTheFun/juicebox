# darlingserver, more than one worker: a microthread made runnable (resume(), a new call) while it is still on its
# way out on another worker (suspend() has set _suspended and not yet jumped to its top) was put on the queue, found
# running by the worker that took it ("attempt to re-run already running microthread on another thread") and dropped:
# nothing ran it again, and a boot stalled with every program waiting for a reply. Such a run is now remembered and
# made once the microthread has left its worker. (One worker never meets it: nothing else runs in between.)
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

edit("/internal-include/darlingserver/thread.hpp", "_runAskedWhileRunning", [
    ("		bool _running = false;\n",
     "		bool _running = false;\n		bool _runAskedWhileRunning = false; // (juicebox) a run that found it still running on another worker\n"),
])
edit("/src/thread.cpp", "_runAskedWhileRunning", [
    ("""	if (_running) {
		// this is probably an error
		microthreadLog.warning() << _tid << "(" << _nstid << "): attempt to re-run already running microthread on another thread" << microthreadLog.endLog;
		_rwlock.unlock();
""",
     """	if (_running) {
		// (juicebox) it is still on its way out on another worker (suspend() sets _suspended before it leaves): the run
		// is made when it has left (doneWorking), or it is lost
		_runAskedWhileRunning = true;
		_rwlock.unlock();
"""),
    ("""	if (_running) {
		dtape_thread_exiting(_dtapeThread);
		currentThreadVar = nullptr;
		_running = false;
	}
""",
     """	if (_running) {
		dtape_thread_exiting(_dtapeThread);
		currentThreadVar = nullptr;
		_running = false;
	}
	bool runAsked = std::exchange(_runAskedWhileRunning, false); // (juicebox)
"""),
    ("""		else if (!_terminating && !_dead && _pendingCall && !_pendingCallOverride) {""",
     """		else if (runAsked && !_terminating && !_dead && _suspended && !_pendingCall) {
			// (juicebox) a resume that came while it was still leaving its worker
			Server::sharedInstance().scheduleThread(shared_from_this());
		}
		else if (!_terminating && !_dead && _pendingCall && !_pendingCallOverride) {"""),
])
print("rerun: in place")
