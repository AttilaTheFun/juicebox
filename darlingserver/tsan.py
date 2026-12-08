# darlingserver under ThreadSanitizer (a debug build: cmake -DJUICEBOX_TSAN=ON -DDSERVER_SINGLE_THREADED=OFF, then
# ninja darlingserver). Calls run as microthreads that move between workers by getcontext()/setcontext(); TSan is
# told of each switch as a switch of fibers (one per microthread, and each worker's own), as DSERVER_ASAN tells ASan,
# so it follows each microthread's stack and orders what a microthread did before it moved to another worker.
# Every edit is made where it is missing: python3 tsan.py <darlingserver source directory>
import re, sys
d = sys.argv[1]

def edit(path, check, apply):
    p = d + path
    s = open(p).read()
    if check in s:
        return
    t = apply(s)
    assert t != s and check in t, path
    open(p, "w").write(t)

def cmake(s):
    old = 'option(DSERVER_ASAN "Build darlingserver with ASAN" OFF)\n'
    assert s.count(old) == 1, "CMakeLists.txt: DSERVER_ASAN is not as expected"
    return s.replace(old, old + """
# (juicebox) ThreadSanitizer, with the microthread switches as fibers (thread.cpp); for the multi-worker server
option(JUICEBOX_TSAN "Build darlingserver with ThreadSanitizer (juicebox)" OFF)
if (JUICEBOX_TSAN)
	add_compile_options(-fsanitize=thread -g)
	add_link_options(-fsanitize=thread)
	add_compile_definitions(JUICEBOX_TSAN=1)
endif()
""", 1)
edit("/CMakeLists.txt", "JUICEBOX_TSAN", cmake)

# libsimple's locks (the duct-tape's mutexes take its queue lock, and a microthread's suspension hands one over) are
# C11 atomics TSan follows only when they are instrumented too: without, every access under them reads as a race
def libsimple(s):
    old = "	target_compile_definitions(libsimple_darlingserver PRIVATE\n		LIBSIMPLE_LINUX=1\n	)\n"
    assert s.count(old) == 1, "libsimple's CMakeLists.txt: libsimple_darlingserver is not as expected"
    return s.replace(old, old + """	if (JUICEBOX_TSAN) # (juicebox: darlingserver's ThreadSanitizer build)
		target_compile_options(libsimple_darlingserver PRIVATE -fsanitize=thread -g)
	endif()
""", 1)
edit("/../../libsimple/CMakeLists.txt", "JUICEBOX_TSAN", libsimple)

def header(s):
    old = "		StackPool::Stack _stack;\n"
    assert s.count(old) == 1, "thread.hpp: _stack is not as expected"
    return s.replace(old, old + "#if JUICEBOX_TSAN\n		void* _tsanFiber = nullptr; // this microthread's\n		void* _tsanTopFiber = nullptr; // the worker's it runs on\n#endif\n", 1)
edit("/internal-include/darlingserver/thread.hpp", "_tsanFiber", header)

def thread(s):
    old = "#if DSERVER_ASAN\n	#include <sanitizer/asan_interface.h>\n#endif\n"
    assert s.count(old) == 1, "thread.cpp: the ASan include is not as expected"
    s = s.replace(old, old + """
#if JUICEBOX_TSAN
	#include <sanitizer/tsan_interface.h>
	// into a microthread (its fiber made at its first run), or back to the worker it runs on
	#define JUICEBOX_TSAN_INTO(t) do { if (!(t)->_tsanFiber) (t)->_tsanFiber = __tsan_create_fiber(0); __tsan_switch_to_fiber((t)->_tsanFiber, 0); } while (0)
	#define JUICEBOX_TSAN_TOP(t) __tsan_switch_to_fiber((t)->_tsanTopFiber, 0)
#else
	#define JUICEBOX_TSAN_INTO(t) do {} while (0)
	#define JUICEBOX_TSAN_TOP(t) do {} while (0)
#endif
""", 1)
    old = "	getcontext(&_topContext);\n"
    assert s.count(old) == 1, "thread.cpp: doWork's getcontext is not as expected"
    s = s.replace(old, "#if JUICEBOX_TSAN\n	_tsanTopFiber = __tsan_get_current_fiber();\n#endif\n" + old, 1)
    n = 0
    def site(m):
        nonlocal n
        n += 1
        indent, obj, ctx = m.group(1), m.group(2), m.group(3)
        who = "self" if obj else "this"
        mark = "JUICEBOX_TSAN_TOP" if ctx == "_topContext" else "JUICEBOX_TSAN_INTO"
        return f"{indent}{mark}({who});\n{m.group(0)}"
    s = re.sub(r"^(\t+)setcontext\(&(self->)?(\w+)\);\n", site, s, flags=re.M)
    assert n == 10, ("thread.cpp: setcontext sites", n)
    old = "DarlingServer::Thread::~Thread() noexcept(false) {\n"
    assert s.count(old) == 1, "thread.cpp: ~Thread is not as expected"
    s = s.replace(old, old + "#if JUICEBOX_TSAN\n	if (_tsanFiber) __tsan_destroy_fiber(_tsanFiber);\n#endif\n", 1)
    return s
edit("/src/thread.cpp", "JUICEBOX_TSAN_INTO", thread)

# a duct-tape panic prints where it came from (TSan's symbolized stack; nothing in other builds, the symbol is weak)
def stubs(s):
    old = '	printf("\\n");\n	fflush(stdout);\n	abort();\n};\n'
    assert s.count(old) == 1, "stubs.c: panic() is not as expected"
    return s.replace(old, '	printf("\\n");\n	fflush(stdout);\n	{ extern void __sanitizer_print_stack_trace(void) __attribute__((weak)); if (__sanitizer_print_stack_trace) { __sanitizer_print_stack_trace(); } }\n	abort();\n};\n', 1)
edit("/duct-tape/src/stubs.c", "__sanitizer_print_stack_trace", stubs)
print("tsan: in place")
