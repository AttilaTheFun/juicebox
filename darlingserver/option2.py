# Option 2 of docs/per-processor-server.md (draft, not applied by install.sh): while a microthread impersonates another
# thread, it lends that thread's task only, and its waits are its own. python3 option2.py <darlingserver source>
import sys
d = sys.argv[1]  # darlingserver source directory

def edit(path, check, pairs, within=None):
    p = d + path
    s = open(p).read()
    if check in s:
        return
    a, b = 0, len(s)
    if within:
        a = s.index(within[0]); b = s.index(within[1], a)
    part = s[a:b]
    for old, new in pairs:
        assert part.count(old) == 1, (path, old, part.count(old))
        part = part.replace(old, new, 1)
    open(p, "w").write(s[:a] + part + s[b:])

# the current thread is the microthread that runs; the impersonated thread is only the identity
edit("/src/server.cpp", "juicebox_identity_dtape_thread", [
    ("""	static dtape_thread_t* dtape_hook_current_thread(void) {
		auto thread = DarlingServer::Thread::currentThreadRaw();
		if (!thread) {
			return NULL;
		}
		if (auto fakeThread = thread->_impersonatingRaw.load(std::memory_order_acquire)) {
			thread = fakeThread;
		}
		return thread->_dtapeThread;
	};
""", """	// (juicebox) the thread that runs, also while it impersonates another: its waits are its own, and their wakeups
	// reach it. What it lends from the impersonated thread is the task (juicebox_identity_dtape_thread()).
	static dtape_thread_t* dtape_hook_current_thread(void) {
		auto thread = DarlingServer::Thread::currentThreadRaw();
		if (!thread) {
			return NULL;
		}
		return thread->_dtapeThread;
	};

	// (juicebox) the thread whose task is the current one: the impersonated thread while one is impersonated
	static dtape_thread_t* juicebox_identity_dtape_thread(void) {
		auto thread = DarlingServer::Thread::currentThreadRaw();
		if (!thread) {
			return NULL;
		}
		if (auto fakeThread = thread->_impersonatingRaw.load(std::memory_order_acquire)) {
			thread = fakeThread;
		}
		return thread->_dtapeThread;
	};
"""),
])
p = d + "/src/server.cpp"
s = open(p).read()
if 'extern "C" dtape_thread_t* juicebox_identity_dtape_thread' not in s:
    i = s.index("struct DTapeHooks {")
    j = s.index("\n};\n", i) + len("\n};\n")
    s = s[:j] + '\nextern "C" dtape_thread_t* juicebox_identity_dtape_thread(void) {\n	return DTapeHooks::juicebox_identity_dtape_thread();\n};\n' + s[j:]
    open(p, "w").write(s)

edit("/duct-tape/src/thread.c", "juicebox_identity_thread", [
    ("""thread_t current_thread(void) {
	dtape_thread_t* thread = dtape_hooks->current_thread();
	return thread ? &thread->xnu_thread : NULL;
};
""", """thread_t current_thread(void) {
	dtape_thread_t* thread = dtape_hooks->current_thread();
	return thread ? &thread->xnu_thread : NULL;
};

// (juicebox) the thread whose task and map are the current ones (current_task(), current_map()): the thread that
// runs, or the one it impersonates (server.cpp)
dtape_thread_t* juicebox_identity_dtape_thread(void);
thread_t juicebox_identity_thread(void) {
	dtape_thread_t* thread = juicebox_identity_dtape_thread();
	return thread ? &thread->xnu_thread : NULL;
};
"""),
])
edit("/duct-tape/xnu/osfmk/kern/task.h", "juicebox_identity_thread", [
    ("#define current_task_fast()     (current_thread()->task)\n",
     "// (juicebox) the task of the thread that runs, or of the one it impersonates (duct-tape/src/thread.c)\nextern thread_t juicebox_identity_thread(void);\n#define current_task_fast()     (juicebox_identity_thread()->task)\n"),
])
edit("/duct-tape/xnu/osfmk/vm/vm_map.h", "juicebox_identity_thread", [
    ("#define current_map_fast()      (current_thread()->map)\n",
     "// (juicebox) the map of the thread that runs, or of the one it impersonates (duct-tape/src/thread.c)\nextern thread_t juicebox_identity_thread(void);\n#define current_map_fast()      (juicebox_identity_thread()->map)\n"),
])
# identity reached through the thread
for path, old, new in [
    ("/duct-tape/xnu/osfmk/ipc/ipc_kmsg.c", "	trailer->msgh_sender = current_thread()->task->sec_token;\n	trailer->msgh_audit = dtape_task_audit_token(current_thread()->task);\n",
     "	trailer->msgh_sender = current_task()->sec_token;\n	trailer->msgh_audit = dtape_task_audit_token(current_task());\n"),
    ("/duct-tape/xnu/osfmk/ipc/mach_msg.c", "	trailer->msgh_sender = current_thread()->task->sec_token;\n	trailer->msgh_audit = dtape_task_audit_token(current_thread()->task);\n",
     "	trailer->msgh_sender = current_task()->sec_token;\n	trailer->msgh_audit = dtape_task_audit_token(current_task());\n"),
    ("/duct-tape/xnu/osfmk/kern/ipc_mig.c", "		max_trailer->msgh_sender = current_thread()->task->sec_token;\n		max_trailer->msgh_audit = dtape_task_audit_token(current_thread()->task);\n",
     "		max_trailer->msgh_sender = current_task()->sec_token;\n		max_trailer->msgh_audit = dtape_task_audit_token(current_task());\n"),
    ("/duct-tape/src/memory.c", "		error = vm_map_copy_overwrite(current_thread()->map,\n", "		error = vm_map_copy_overwrite(current_map(),\n"),
    ("/duct-tape/xnu/osfmk/ipc/mach_port.c", "	if (t->task->task_exc_guard & TASK_EXC_GUARD_MP_FATAL) {\n", "	if (current_task()->task_exc_guard & TASK_EXC_GUARD_MP_FATAL) {\n"),
]:
    p = d + path
    s = open(p).read()
    if new not in s:
        assert s.count(old) == 1, (path, old, s.count(old))
        open(p, "w").write(s.replace(old, new, 1))
# memory reserved for a retried receive stays with the impersonated thread (Kqchan's handlers are a pool)
for fn in ("kern_return_t dtape_thread_reserve_region(vm_map_t map, const void* key, vm_size_t size) {", "uintptr_t dtape_thread_take_reserved_region(const void* key) {"):
    p = d + "/duct-tape/src/memory.c"
    s = open(p).read()
    a = s.index(fn); b = s.index("\n};\n", a)
    part = s[a:b]
    if "juicebox_identity_thread()" not in part:
        old = "	dtape_thread_t* thread = dtape_thread_for_xnu_thread(current_thread());\n"
        assert part.count(old) == 1, fn
        part = part.replace(old, "	// (juicebox) kept with the thread whose receive it is, also while another impersonates it\n	dtape_thread_t* thread = dtape_thread_for_xnu_thread(juicebox_identity_thread());\n", 1)
        if "thread_t juicebox_identity_thread(void);" not in s[:a]:
            s = s[:a] + "thread_t juicebox_identity_thread(void);\n\n" + part + s[b:]
        else:
            s = s[:a] + part + s[b:]
        open(p, "w").write(s)
print("option 2: in place")
