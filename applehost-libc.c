// What applehost and Darling's emulation took from Darling's libSystem, for an applehost that is one image: the
// emulation's objects linked in, loaded by mldr with no dyld and no libraries of Darling's (build-applehost.sh).
//
// Why: applehost was a program of Darling's, so every start of every program of Apple's began with Darling's dyld
// loading it and the 45 libraries of Darling's libSystem (their fixups, their initializers, their calls of the
// server): half the time of a start, before Apple's dyld had run an instruction. applehost itself calls some forty
// plain functions of them, and the emulation some forty more: these.
//
// What is here is as small as its callers allow: strings, a formatter, an allocator, locks on Linux futexes, keys in
// the kernel side's TSD, SHA-1 and SHA-256 (for the code directory's hash), directory reading, and the start.
#include <dirent.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LINUX_NR_getdents64 61
#define LINUX_NR_futex 98
#define LINUX_NR_clock_gettime 113
#define LINUX_NR_sched_yield 124
#define LINUX_NR_getpid 172
#define LINUX_NR_munmap 215
#define LINUX_NR_mmap 222

static long linux_call(long a1, long a2, long a3, long a4, long a5, long a6, int nr)
{
	register long x0 __asm__("x0") = a1;
	register long x1 __asm__("x1") = a2;
	register long x2 __asm__("x2") = a3;
	register long x3 __asm__("x3") = a4;
	register long x4 __asm__("x4") = a5;
	register long x5 __asm__("x5") = a6;
	register long x8 __asm__("x8") = nr;
	__asm__ volatile("svc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x8) : "memory");
	return x0;
}

// ---- memory and strings

void* memcpy(void* to, const void* from, size_t n)
{
	uint8_t* d = to;
	const uint8_t* s = from;
	for (; n >= 8; n -= 8, d += 8, s += 8)
		__builtin_memcpy_inline(d, s, 8);
	while (n--)
		*d++ = *s++;
	return to;
}

void* memmove(void* to, const void* from, size_t n)
{
	uint8_t* d = to;
	const uint8_t* s = from;
	if (d <= s || d >= s + n)
		return memcpy(to, from, n);
	while (n--)
		d[n] = s[n];
	return to;
}

void* memset(void* to, int value, size_t n)
{
	uint8_t* d = to;
	uint64_t eight = 0x0101010101010101ull * (uint8_t) value;
	for (; n >= 8; n -= 8, d += 8)
		__builtin_memcpy_inline(d, &eight, 8);
	while (n--)
		*d++ = (uint8_t) value;
	return to;
}

void bzero(void* to, size_t n) { memset(to, 0, n); }

void* memchr(const void* in, int value, size_t n)
{
	for (const uint8_t* p = in; n--; p++)
		if (*p == (uint8_t) value)
			return (void*) p;
	return NULL;
}

int memcmp(const void* a, const void* b, size_t n)
{
	const uint8_t* x = a;
	const uint8_t* y = b;
	for (; n--; x++, y++)
		if (*x != *y)
			return *x - *y;
	return 0;
}

size_t strlen(const char* s)
{
	const char* p = s;
	while (*p)
		p++;
	return p - s;
}

size_t strnlen(const char* s, size_t most)
{
	size_t n = 0;
	while (n < most && s[n])
		n++;
	return n;
}

int strcmp(const char* a, const char* b)
{
	for (; *a && *a == *b; a++, b++)
		;
	return (uint8_t) *a - (uint8_t) *b;
}

int strncmp(const char* a, const char* b, size_t n)
{
	for (; n && *a && *a == *b; a++, b++, n--)
		;
	return n ? (uint8_t) *a - (uint8_t) *b : 0;
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int strncasecmp_l(const char* a, const char* b, size_t n, void* locale)
{
	for (; n && *a && lower(*a) == lower(*b); a++, b++, n--)
		;
	return n ? lower((uint8_t) *a) - lower((uint8_t) *b) : 0;
}

char* strcpy(char* to, const char* from)
{
	char* d = to;
	while ((*d++ = *from++))
		;
	return to;
}

char* strncpy(char* to, const char* from, size_t n)
{
	size_t i = 0;
	for (; i < n && from[i]; i++)
		to[i] = from[i];
	for (; i < n; i++)
		to[i] = 0;
	return to;
}

char* strcat(char* to, const char* from)
{
	strcpy(to + strlen(to), from);
	return to;
}

char* strncat(char* to, const char* from, size_t n)
{
	char* d = to + strlen(to);
	while (n-- && *from)
		*d++ = *from++;
	*d = 0;
	return to;
}

char* strchr(const char* s, int c)
{
	for (;; s++)
	{
		if (*s == (char) c)
			return (char*) s;
		if (!*s)
			return NULL;
	}
}

char* strrchr(const char* s, int c)
{
	const char* last = NULL;
	for (;; s++)
	{
		if (*s == (char) c)
			last = s;
		if (!*s)
			return (char*) last;
	}
}

char* strstr(const char* in, const char* what)
{
	size_t n = strlen(what);
	if (!n)
		return (char*) in;
	for (; *in; in++)
		if (*in == *what && strncmp(in, what, n) == 0)
			return (char*) in;
	return NULL;
}

char* strtok_r(char* s, const char* separators, char** rest)
{
	if (!s)
		s = *rest;
	while (*s && strchr(separators, *s))
		s++;
	if (!*s)
	{
		*rest = s;
		return NULL;
	}
	char* token = s;
	while (*s && !strchr(separators, *s))
		s++;
	if (*s)
		*s++ = 0;
	*rest = s;
	return token;
}

void* memccpy(void* to, const void* from, int stop, size_t n)
{
	uint8_t* d = to;
	for (const uint8_t* p = from; n--; p++)
		if ((*d++ = *p) == (uint8_t) stop)
			return d;
	return NULL;
}

size_t strlcpy(char* to, const char* from, size_t room)
{
	size_t n = strlen(from);
	if (room)
	{
		size_t copied = n < room - 1 ? n : room - 1;
		memcpy(to, from, copied);
		to[copied] = 0;
	}
	return n;
}

size_t strlcat(char* to, const char* from, size_t room)
{
	size_t have = strnlen(to, room);
	return have == room ? have + strlen(from) : have + strlcpy(to + have, from, room - have);
}

int isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

unsigned long long strtoull(const char* s, char** end, int base)
{
	unsigned long long v = 0;
	while (isspace(*s))
		s++;
	if (*s == '+')
		s++;
	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
	{
		s += 2;
		base = 16;
	}
	if (base == 0)
		base = *s == '0' ? 8 : 10;
	for (;; s++)
	{
		int digit = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'a' && *s <= 'z' ? *s - 'a' + 10 : *s >= 'A' && *s <= 'Z' ? *s - 'A' + 10 : 99;
		if (digit >= base)
			break;
		v = v * base + digit;
	}
	if (end)
		*end = (char*) s;
	return v;
}

long atol(const char* s)
{
	while (isspace(*s))
		s++;
	bool negative = *s == '-';
	if (*s == '-' || *s == '+')
		s++;
	long v = 0;
	for (; *s >= '0' && *s <= '9'; s++)
		v = v * 10 + (*s - '0');
	return negative ? -v : v;
}

int atoi(const char* s) { return (int) atol(s); }

void* __memcpy_chk(void* to, const void* from, size_t n, size_t room) { return memcpy(to, from, n); }
void* __memmove_chk(void* to, const void* from, size_t n, size_t room) { return memmove(to, from, n); }
char* __strcpy_chk(char* to, const char* from, size_t room) { return strcpy(to, from); }
char* __strncpy_chk(char* to, const char* from, size_t n, size_t room) { return strncpy(to, from, n); }
char* __strcat_chk(char* to, const char* from, size_t room) { return strcat(to, from); }
char* __strncat_chk(char* to, const char* from, size_t n, size_t room) { return strncat(to, from, n); }
// (Ubuntu 26.04's clang fortifies strlcpy and strlcat as well: "___strlcpy_chk" undefined in applehost's link, from the
// emulation's sys_handle_to_name; memset's for good measure)
size_t __strlcpy_chk(char* to, const char* from, size_t n, size_t room) { return strlcpy(to, from, n); }
size_t __strlcat_chk(char* to, const char* from, size_t n, size_t room) { return strlcat(to, from, n); }
void* __memset_chk(void* to, int c, size_t n, size_t room) { return memset(to, c, n); }

// ---- a formatter: %d %i %u %x %X %p %s %c %%, with - and 0, a width and a precision (numbers or *), and h l ll z j t

struct output
{
	char* at;
	size_t room, length;
};

static void put(struct output* out, char c)
{
	if (out->length + 1 < out->room)
		out->at[out->length] = c;
	out->length++;
}

int vsnprintf(char* to, size_t room, const char* format, va_list list)
{
	struct output out = { to, room, 0 };
	for (const char* f = format; *f; f++)
	{
		if (*f != '%')
		{
			put(&out, *f);
			continue;
		}
		f++;
		bool left = false, zero = false, alternate = false, plus = false;
		for (;; f++)
		{
			if (*f == '-')
				left = true;
			else if (*f == '0')
				zero = true;
			else if (*f == '#')
				alternate = true;
			else if (*f == '+')
				plus = true;
			else if (*f != ' ')
				break;
		}
		int width = 0, precision = -1;
		if (*f == '*')
		{
			width = va_arg(list, int);
			f++;
			if (width < 0)
			{
				left = true;
				width = -width;
			}
		}
		else
			for (; *f >= '0' && *f <= '9'; f++)
				width = width * 10 + (*f - '0');
		if (*f == '.')
		{
			f++;
			precision = 0;
			if (*f == '*')
			{
				precision = va_arg(list, int);
				f++;
			}
			else
				for (; *f >= '0' && *f <= '9'; f++)
					precision = precision * 10 + (*f - '0');
		}
		int size = 4;
		for (;; f++)
		{
			if (*f == 'l' || *f == 'z' || *f == 'j' || *f == 't' || *f == 'q')
				size = 8;
			else if (*f != 'h')
				break;
		}
		char digits[24];
		const char* text = digits;
		size_t length = 0;
		char sign = 0;
		const char* prefix = "";
		if (*f == 's')
		{
			text = va_arg(list, const char*);
			if (!text)
				text = "(null)";
			length = precision >= 0 ? strnlen(text, precision) : strlen(text);
			zero = false;
		}
		else if (*f == 'c')
		{
			digits[0] = (char) va_arg(list, int);
			length = 1;
			zero = false;
		}
		else if (*f == 'd' || *f == 'i' || *f == 'u' || *f == 'x' || *f == 'X' || *f == 'p' || *f == 'o')
		{
			uint64_t v;
			if (*f == 'p')
			{
				v = (uint64_t) va_arg(list, void*);
				prefix = "0x";
			}
			else if (*f == 'd' || *f == 'i')
			{
				int64_t s = size == 8 ? va_arg(list, int64_t) : va_arg(list, int);
				sign = s < 0 ? '-' : plus ? '+' : 0;
				v = s < 0 ? 0 - (uint64_t) s : (uint64_t) s;
			}
			else
				v = size == 8 ? va_arg(list, uint64_t) : va_arg(list, unsigned);
			unsigned base = *f == 'x' || *f == 'X' || *f == 'p' ? 16 : *f == 'o' ? 8 : 10;
			const char* set = *f == 'X' ? "0123456789ABCDEF" : "0123456789abcdef";
			if (alternate && base == 16 && v)
				prefix = *f == 'X' ? "0X" : "0x";
			char* end = digits + sizeof(digits);
			char* p = end;
			do
				*--p = set[v % base];
			while (v /= base);
			while (precision > end - p && p > digits)
				*--p = '0';
			if (precision >= 0)
				zero = false;
			text = p;
			length = end - p;
		}
		else if (*f == '%')
		{
			digits[0] = '%';
			length = 1;
		}
		else
		{
			if (!*f)
				break;
			continue;
		}
		size_t whole = length + (sign ? 1 : 0) + strlen(prefix);
		if (!left && !zero)
			for (size_t i = whole; i < (size_t) width; i++)
				put(&out, ' ');
		if (sign)
			put(&out, sign);
		for (const char* p = prefix; *p; p++)
			put(&out, *p);
		if (!left && zero)
			for (size_t i = whole; i < (size_t) width; i++)
				put(&out, '0');
		for (size_t i = 0; i < length; i++)
			put(&out, text[i]);
		if (left)
			for (size_t i = whole; i < (size_t) width; i++)
				put(&out, ' ');
	}
	if (room)
		to[out.length < room ? out.length : room - 1] = 0;
	return (int) out.length;
}

int snprintf(char* to, size_t room, const char* format, ...)
{
	va_list list;
	va_start(list, format);
	int n = vsnprintf(to, room, format, list);
	va_end(list);
	return n;
}

int sprintf(char* to, const char* format, ...)
{
	va_list list;
	va_start(list, format);
	int n = vsnprintf(to, 0x10000, format, list);
	va_end(list);
	return n;
}

char* strerror(int error)
{
	static char text[32];
	snprintf(text, sizeof(text), "error %d", error);
	return text;
}

// ---- what a compiler's code asks for

uintptr_t __stack_chk_guard = 0x00a5c35a69963c00ull;

extern void _exit(int status) __attribute__((noreturn));
extern long write(int fd, const void* from, size_t n);

static void say(const char* text) { write(2, text, strlen(text)); }

void abort(void)
{
	say("applehost: abort\n");
	__builtin_trap();
}

void __stack_chk_fail(void)
{
	say("applehost: a stack's guard value was overwritten\n");
	__builtin_trap();
}

void __assert_rtn(const char* function, const char* file, int line, const char* what)
{
	char text[512];
	snprintf(text, sizeof(text), "applehost: assertion failed: %s, %s:%d (%s)\n", what ? what : "", file ? file : "", line, function ? function : "");
	say(text);
	__builtin_trap();
}

// (128 bits by 128: applehost's clock arithmetic divides by small constants)
unsigned __int128 __udivti3(unsigned __int128 n, unsigned __int128 d)
{
	if (!d)
		__builtin_trap();
	unsigned __int128 q = 0, r = 0;
	for (int i = 127; i >= 0; i--)
	{
		r = (r << 1) | ((n >> i) & 1);
		if (r >= d)
		{
			r -= d;
			q |= (unsigned __int128) 1 << i;
		}
	}
	return q;
}

void __clear_cache(void* from, void* to)
{
	uint64_t type;
	__asm__("mrs %0, ctr_el0" : "=r"(type));
	uint64_t data_line = 4ull << ((type >> 16) & 15), code_line = 4ull << (type & 15);
	for (uint64_t at = (uint64_t) from & ~(data_line - 1); at < (uint64_t) to; at += data_line)
		__asm__ volatile("dc cvau, %0" : : "r"(at));
	__asm__ volatile("dsb ish");
	for (uint64_t at = (uint64_t) from & ~(code_line - 1); at < (uint64_t) to; at += code_line)
		__asm__ volatile("ic ivau, %0" : : "r"(at));
	__asm__ volatile("dsb ish");
	__asm__ volatile("isb");
}

// A thread-local variable's address: libkqueue keeps the events it reads from Linux, and the text of its debugging
// dumps, in such variables. They live in the kernel side's block of the thread (applehost.c, kernel_identity: 32 KB,
// zero when the thread starts, its TSD 224 bytes in), 16 KB in; a thread with no block yet has the first thread's.
// (called with the variable's descriptor in x0, whose third word is the variable's offset; may change x0, x16 and
// x17 only: every other register, the vector registers a caller may hold arguments in with them, is kept)
extern void* sys_thread_get_tsd_base(void);
static char no_thread_locals[0x2000];

char* thread_local_area(void)
{
	char* base = sys_thread_get_tsd_base();
	return base ? base - 224 + 0x4000 : no_thread_locals;
}

__asm__(".globl __tlv_bootstrap\n"
	".p2align 2\n"
	"__tlv_bootstrap:\n"
	"	stp x29, x30, [sp, #-288]!\n"
	"	mov x29, sp\n"
	"	stp x0, x1, [sp, #16]\n"
	"	stp x2, x3, [sp, #32]\n"
	"	stp x4, x5, [sp, #48]\n"
	"	stp x6, x7, [sp, #64]\n"
	"	stp x8, x9, [sp, #80]\n"
	"	stp x10, x11, [sp, #96]\n"
	"	stp x12, x13, [sp, #112]\n"
	"	stp x14, x15, [sp, #128]\n"
	"	stp q0, q1, [sp, #144]\n"
	"	stp q2, q3, [sp, #176]\n"
	"	stp q4, q5, [sp, #208]\n"
	"	stp q6, q7, [sp, #240]\n"
	"	bl _thread_local_area\n"
	"	mov x17, x0\n"
	"	ldp q6, q7, [sp, #240]\n"
	"	ldp q4, q5, [sp, #208]\n"
	"	ldp q2, q3, [sp, #176]\n"
	"	ldp q0, q1, [sp, #144]\n"
	"	ldp x14, x15, [sp, #128]\n"
	"	ldp x12, x13, [sp, #112]\n"
	"	ldp x10, x11, [sp, #96]\n"
	"	ldp x8, x9, [sp, #80]\n"
	"	ldp x6, x7, [sp, #64]\n"
	"	ldp x4, x5, [sp, #48]\n"
	"	ldp x2, x3, [sp, #32]\n"
	"	ldp x0, x1, [sp, #16]\n"
	"	ldp x29, x30, [sp], #288\n"
	"	ldr x16, [x0, #16]\n"
	"	add x0, x17, x16\n"
	"	ret\n");

// ---- locks, on Linux futexes
//
// A lock is a word: 0 when free, otherwise the "generation" of the process that holds it. A fork's child has one
// thread and a copy of every lock, some of them held by threads it does not have: Darling's libSystem set those
// right in handlers it ran in the child. Here the child is a new generation (lock_forked, which applehost calls in
// a fork's child; a waiter also sees it by the process's ID, for the child of the emulation's own posix_spawn, which
// execs without coming back here), and a lock held by an earlier generation is free for the taking.
// pthread's structures begin with a signature word that their static initializers set: the lock is the word after.

// The top bit of a held lock says that someone waits for it. Only then does whoever unlocks it make the system call that
// wakes one: with the call at every unlock, nearly half of all the futex calls of a busy program woke no one.
#define LOCK_WAITED_FOR 0x80000000u

static uint32_t lock_generation = 1;
static int lock_process;

void lock_forked(void)
{
	lock_process = (int) linux_call(0, 0, 0, 0, 0, 0, LINUX_NR_getpid);
	lock_generation = lock_generation == 0x7fffffff ? 1 : lock_generation + 1;
}

static void lock_take(uint32_t* word)
{
	// (once this thread has waited it takes the lock with the bit set, as others may be waiting still)
	uint32_t waited = 0;
	for (int spins = 0;; spins++)
	{
		uint32_t held = 0, generation = __atomic_load_n(&lock_generation, __ATOMIC_RELAXED);
		if (__atomic_compare_exchange_n(word, &held, generation | waited, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
			return;
		if ((held & ~LOCK_WAITED_FOR) != generation)
		{
			// held since before a fork, by a thread this process does not have
			if (held && __atomic_compare_exchange_n(word, &held, generation | waited, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
				return;
			continue;
		}
		if (spins < 40)
			continue;
		if ((int) linux_call(0, 0, 0, 0, 0, 0, LINUX_NR_getpid) != lock_process)
		{
			lock_forked();
			continue;
		}
		if (!(held & LOCK_WAITED_FOR)
			&& !__atomic_compare_exchange_n(word, &held, held | LOCK_WAITED_FOR, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
			continue;
		waited = LOCK_WAITED_FOR;
		// (and a wait ends by itself after 2 ms)
		struct { long seconds, nanoseconds; } wait = { 0, 2000000 };
		linux_call((long) word, 0x80 /* FUTEX_WAIT | FUTEX_PRIVATE_FLAG */, held | LOCK_WAITED_FOR, (long) &wait, 0, 0, LINUX_NR_futex);
	}
}

static void lock_give(uint32_t* word)
{
	if (__atomic_exchange_n(word, 0, __ATOMIC_RELEASE) & LOCK_WAITED_FOR)
		linux_call((long) word, 0x81 /* FUTEX_WAKE | FUTEX_PRIVATE_FLAG */, 1, 0, 0, 0, LINUX_NR_futex);
}

struct opaque_lock
{
	long signature;
	uint32_t word, depth;
	uint64_t owner;
};

extern void* sys_thread_get_tsd_base(void);

// (who holds it, for a lock taken again by its holder: the kernel side's TSD of the thread, which every thread has
// its own; 1 before the first thread has one)
static uint64_t me(void)
{
	uint64_t base = (uint64_t) sys_thread_get_tsd_base();
	return base ? base : 1;
}

int pthread_mutex_init(void* mutex, const void* attributes)
{
	struct opaque_lock* lock = mutex;
	lock->word = lock->depth = 0;
	lock->owner = 0;
	return 0;
}

// (every mutex may be taken again by the thread that holds it: none of the callers counts on the error)
int pthread_mutex_lock(void* mutex)
{
	struct opaque_lock* lock = mutex;
	uint64_t self = me();
	if (__atomic_load_n(&lock->owner, __ATOMIC_RELAXED) == self && (__atomic_load_n(&lock->word, __ATOMIC_RELAXED) & ~LOCK_WAITED_FOR) == lock_generation)
	{
		lock->depth++;
		return 0;
	}
	lock_take(&lock->word);
	__atomic_store_n(&lock->owner, self, __ATOMIC_RELAXED);
	lock->depth = 0;
	return 0;
}

int pthread_mutex_unlock(void* mutex)
{
	struct opaque_lock* lock = mutex;
	if (lock->depth)
	{
		lock->depth--;
		return 0;
	}
	__atomic_store_n(&lock->owner, 0, __ATOMIC_RELAXED);
	lock_give(&lock->word);
	return 0;
}

// A read-write lock: a count of its readers, or -1 while it is held for writing. Readers must not wait for each
// other: the emulation's are held for reading by threads that wait for events, and taken for reading again by the
// thread that holds them. (As with the locks above, one left held by threads a fork's child does not have is
// nobody's: it starts anew in a new generation.)
struct opaque_rwlock
{
	long signature;
	int state;
	uint32_t generation, starting, waiting; // waiting: how many threads wait for a change of the state
};

static struct opaque_rwlock* current(void* lock)
{
	struct opaque_rwlock* rw = lock;
	if (__atomic_load_n(&rw->generation, __ATOMIC_ACQUIRE) != __atomic_load_n(&lock_generation, __ATOMIC_RELAXED))
	{
		lock_take(&rw->starting);
		if (rw->generation != lock_generation)
		{
			__atomic_store_n(&rw->state, 0, __ATOMIC_RELAXED);
			__atomic_store_n(&rw->waiting, 0, __ATOMIC_RELAXED);
			__atomic_store_n(&rw->generation, lock_generation, __ATOMIC_RELEASE);
		}
		lock_give(&rw->starting);
	}
	return rw;
}

static void rwlock_wait(struct opaque_rwlock* rw, int state, int spins)
{
	if (spins < 40)
		return;
	if ((int) linux_call(0, 0, 0, 0, 0, 0, LINUX_NR_getpid) != lock_process)
	{
		lock_forked();
		return;
	}
	struct { long seconds, nanoseconds; } wait = { 0, 2000000 };
	// (counted before the kernel looks at the state, and an unlock changes the state before it looks at the count: one of
	// the two sees the other)
	__atomic_fetch_add(&rw->waiting, 1, __ATOMIC_SEQ_CST);
	linux_call((long) &rw->state, 0x80 /* FUTEX_WAIT | FUTEX_PRIVATE_FLAG */, state, (long) &wait, 0, 0, LINUX_NR_futex);
	__atomic_fetch_sub(&rw->waiting, 1, __ATOMIC_SEQ_CST);
}

int pthread_rwlock_init(void* lock, const void* attributes)
{
	struct opaque_rwlock* rw = lock;
	rw->state = 0;
	rw->starting = rw->waiting = 0;
	rw->generation = lock_generation;
	return 0;
}

int pthread_rwlock_rdlock(void* lock)
{
	for (int spins = 0;; spins++)
	{
		struct opaque_rwlock* rw = current(lock);
		int state = __atomic_load_n(&rw->state, __ATOMIC_RELAXED);
		if (state >= 0 && __atomic_compare_exchange_n(&rw->state, &state, state + 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
			return 0;
		if (state < 0)
			rwlock_wait(rw, state, spins);
	}
}

int pthread_rwlock_wrlock(void* lock)
{
	for (int spins = 0;; spins++)
	{
		struct opaque_rwlock* rw = current(lock);
		int state = 0;
		if (__atomic_compare_exchange_n(&rw->state, &state, -1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
			return 0;
		rwlock_wait(rw, state, spins);
	}
}

int pthread_rwlock_unlock(void* lock)
{
	struct opaque_rwlock* rw = lock;
	// (a reader that leaves others reading lets no one in)
	bool free = true;
	if (__atomic_load_n(&rw->state, __ATOMIC_RELAXED) < 0)
		__atomic_store_n(&rw->state, 0, __ATOMIC_SEQ_CST);
	else
		free = __atomic_fetch_sub(&rw->state, 1, __ATOMIC_SEQ_CST) == 1;
	if (free && __atomic_load_n(&rw->waiting, __ATOMIC_SEQ_CST))
		linux_call((long) &rw->state, 0x81 /* FUTEX_WAKE | FUTEX_PRIVATE_FLAG */, 0x7fffffff, 0, 0, 0, LINUX_NR_futex);
	return 0;
}

int pthread_once(void* once, void (*routine)(void))
{
	struct opaque_lock* state = once;
	if (__atomic_load_n(&state->depth, __ATOMIC_ACQUIRE) == 1)
		return 0;
	lock_take(&state->word);
	if (state->depth != 1)
	{
		routine();
		__atomic_store_n(&state->depth, 1, __ATOMIC_RELEASE);
	}
	lock_give(&state->word);
	return 0;
}

// Keys: slots of the kernel side's TSD of a thread (applehost.c, kernel_identity: a block of 32 KB a thread, zero when
// the thread starts, its slots at an offset of 224 bytes). The emulation's own slots are the first few; these start
// at 600 (Darling's own keys are below 512). A value has no destructor run for it at its thread's end: libkqueue's, the only caller's, are freed by it.
static int keys = 600;

int pthread_key_create(unsigned long* key, void (*destructor)(void*))
{
	int next = __atomic_fetch_add(&keys, 1, __ATOMIC_RELAXED);
	if (next >= 1024)
		return 35; // EAGAIN
	*key = next;
	return 0;
}

static void* no_thread_values[1024];

void* pthread_getspecific(unsigned long key)
{
	void** base = sys_thread_get_tsd_base();
	return key < 1024 ? (base ? base : no_thread_values)[key] : NULL;
}

int pthread_setspecific(unsigned long key, const void* value)
{
	void** base = sys_thread_get_tsd_base();
	if (key >= 1024)
		return 22; // EINVAL
	(base ? base : no_thread_values)[key] = (void*) value;
	return 0;
}

int sched_yield(void)
{
	linux_call(0, 0, 0, 0, 0, 0, LINUX_NR_sched_yield);
	return 0;
}

// ---- an allocator: blocks in sizes of powers of two from 32 bytes to 64 KB, cut from megabytes of the system's and
// kept on a list a size when freed; larger ones are mappings of their own. 16 bytes before a block say its size.

struct block
{
	uint64_t size; // of the whole block, this header with it
	struct block* next;
};

static struct block* free_blocks[17];
static uint8_t* arena;
static size_t arena_left;
static uint32_t allocator;

static void* system_memory(size_t size)
{
	long at = linux_call(0x4c0000000000l, size, 3 /* read, write */, 0x22 /* MAP_PRIVATE | MAP_ANONYMOUS */, -1, 0, LINUX_NR_mmap);
	return at < 0 && at > -4096 ? NULL : (void*) at;
}

void* malloc(size_t size)
{
	size_t whole = size + 16;
	if (whole > 0x10000)
	{
		whole = (whole + 0xfff) & ~0xffful;
		struct block* b = system_memory(whole);
		if (!b)
			return NULL;
		b->size = whole;
		return (char*) b + 16;
	}
	int index = 5;
	while (((size_t) 1 << index) < whole)
		index++;
	whole = (size_t) 1 << index;
	lock_take(&allocator);
	struct block* b = free_blocks[index];
	if (b)
		free_blocks[index] = b->next;
	else
	{
		if (arena_left < whole)
		{
			arena = system_memory(0x100000);
			arena_left = arena ? 0x100000 : 0;
		}
		if (arena_left >= whole)
		{
			b = (struct block*) arena;
			arena += whole;
			arena_left -= whole;
		}
	}
	lock_give(&allocator);
	if (!b)
		return NULL;
	b->size = whole;
	return (char*) b + 16;
}

void free(void* memory)
{
	if (!memory)
		return;
	struct block* b = (struct block*) ((char*) memory - 16);
	if (b->size > 0x10000)
	{
		linux_call((long) b, b->size, 0, 0, 0, 0, LINUX_NR_munmap);
		return;
	}
	int index = 5;
	while (((uint64_t) 1 << index) < b->size)
		index++;
	lock_take(&allocator);
	b->next = free_blocks[index];
	free_blocks[index] = b;
	lock_give(&allocator);
}

void* calloc(size_t count, size_t size)
{
	if (size && count > (size_t) -1 / size)
		return NULL;
	void* memory = malloc(count * size);
	// (a mapping of its own is zero already; a block from a list is not)
	if (memory)
		memset(memory, 0, count * size);
	return memory;
}

void* realloc(void* memory, size_t size)
{
	if (!memory)
		return malloc(size);
	struct block* b = (struct block*) ((char*) memory - 16);
	if (size + 16 <= b->size)
		return memory;
	void* larger = malloc(size);
	if (larger)
	{
		memcpy(larger, memory, b->size - 16);
		free(memory);
	}
	return larger;
}

char* strdup(const char* s)
{
	size_t n = strlen(s) + 1;
	char* copy = malloc(n);
	return copy ? memcpy(copy, s, n) : NULL;
}

// ---- the environment, time, files

static const char** environment;

char* getenv(const char* name)
{
	size_t n = strlen(name);
	for (const char** e = environment; e && *e; e++)
		if (strncmp(*e, name, n) == 0 && (*e)[n] == '=')
			return (char*) *e + n + 1;
	return NULL;
}

// (Darwin's clock numbers: 0 is the time of day; 6, 4, 8 and 9 are monotonic ones, 5 the one that stops in sleep)
int clock_gettime(int clock, void* time)
{
	linux_call(clock == 0 ? 0 /* CLOCK_REALTIME */ : clock == 5 ? 1 /* CLOCK_MONOTONIC */ : 7 /* CLOCK_BOOTTIME */, (long) time, 0, 0, 0, 0,
		LINUX_NR_clock_gettime);
	return 0;
}

int gettimeofday(void* time, void* zone)
{
	struct { long seconds, nanoseconds; } now = { 0, 0 };
	linux_call(0, (long) &now, 0, 0, 0, 0, LINUX_NR_clock_gettime);
	if (time)
	{
		((long*) time)[0] = now.seconds;
		((int*) time)[2] = (int) (now.nanoseconds / 1000);
	}
	return 0;
}

// (libkqueue's debugging log: never opened)
void* __stderrp;
void* fopen(const char* path, const char* mode) __asm__("_fopen$DARWIN_EXTSN");
void* fopen(const char* path, const char* mode) { return NULL; }

extern long recvfrom(int fd, void* to, size_t n, int flags, void* address, void* length);
extern long sendto(int fd, const void* from, size_t n, int flags, const void* address, unsigned length);
long recv(int fd, void* to, size_t n, int flags) { return recvfrom(fd, to, n, flags, NULL, NULL); }
long send(int fd, const void* from, size_t n, int flags) { return sendto(fd, from, n, flags, NULL, 0); }

// A directory's names, read with Linux's own call on the descriptor the emulation's open gives (the same number).
extern int open(const char* path, int flags, ...);
extern int close(int fd);

struct directory
{
	int fd;
	long length, at;
	struct dirent entry;
	char names[4096];
};

DIR* opendir(const char* path)
{
	int fd = open(path, 0x100000 /* O_DIRECTORY */);
	if (fd < 0)
		return NULL;
	struct directory* d = malloc(sizeof(*d));
	if (!d)
	{
		close(fd);
		return NULL;
	}
	d->fd = fd;
	d->length = d->at = 0;
	return (DIR*) d;
}

struct dirent* readdir(DIR* directory)
{
	struct directory* d = (struct directory*) directory;
	if (d->at >= d->length)
	{
		d->length = linux_call(d->fd, (long) d->names, sizeof(d->names), 0, 0, 0, LINUX_NR_getdents64);
		d->at = 0;
		if (d->length <= 0)
			return NULL;
	}
	// (Linux: inode 8 bytes, offset 8, record length 2, type 1, name)
	const char* record = d->names + d->at;
	uint16_t record_length;
	memcpy(&record_length, record + 16, 2);
	d->at += record_length;
	memcpy(&d->entry.d_ino, record, 8);
	d->entry.d_type = (uint8_t) record[18];
	size_t n = strnlen(record + 19, sizeof(d->entry.d_name) - 1);
	memcpy(d->entry.d_name, record + 19, n);
	d->entry.d_name[n] = 0;
	d->entry.d_namlen = (uint16_t) n;
	d->entry.d_reclen = sizeof(d->entry);
	return &d->entry;
}

int closedir(DIR* directory)
{
	struct directory* d = (struct directory*) directory;
	close(d->fd);
	free(d);
	return 0;
}

// ---- SHA-1 and SHA-256, of a whole buffer (CommonCrypto's one-call forms)

static uint32_t rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
static uint32_t ror(uint32_t v, int n) { return (v >> n) | (v << (32 - n)); }
static uint32_t big(const uint8_t* p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }

// the message's blocks of 64 bytes in turn, the last ones padded: a 1 bit, zeros, the length in bits
static void blocks(const uint8_t* data, uint32_t length, uint32_t* state, void (*round)(uint32_t*, const uint8_t*))
{
	uint32_t at = 0;
	for (; at + 64 <= length; at += 64)
		round(state, data + at);
	uint8_t last[128] = { 0 };
	uint32_t rest = length - at;
	memcpy(last, data + at, rest);
	last[rest] = 0x80;
	uint32_t whole = rest < 56 ? 64 : 128;
	uint64_t bits = (uint64_t) length * 8;
	for (int i = 0; i < 8; i++)
		last[whole - 1 - i] = (uint8_t) (bits >> (8 * i));
	round(state, last);
	if (whole == 128)
		round(state, last + 64);
}

static void sha1_round(uint32_t* h, const uint8_t* block)
{
	uint32_t w[80];
	for (int i = 0; i < 16; i++)
		w[i] = big(block + 4 * i);
	for (int i = 16; i < 80; i++)
		w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
	for (int i = 0; i < 80; i++)
	{
		uint32_t f = i < 20 ? (b & c) | (~b & d) : i < 40 ? b ^ c ^ d : i < 60 ? (b & c) | (b & d) | (c & d) : b ^ c ^ d;
		uint32_t k = i < 20 ? 0x5a827999 : i < 40 ? 0x6ed9eba1 : i < 60 ? 0x8f1bbcdc : 0xca62c1d6;
		uint32_t t = rol(a, 5) + f + e + k + w[i];
		e = d;
		d = c;
		c = rol(b, 30);
		b = a;
		a = t;
	}
	h[0] += a;
	h[1] += b;
	h[2] += c;
	h[3] += d;
	h[4] += e;
}

unsigned char* CC_SHA1(const void* data, uint32_t length, unsigned char* digest)
{
	uint32_t h[5] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };
	blocks(data, length, h, sha1_round);
	for (int i = 0; i < 20; i++)
		digest[i] = (uint8_t) (h[i / 4] >> (24 - 8 * (i % 4)));
	return digest;
}

static const uint32_t sha256_constants[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
	0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
	0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
	0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
	0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
	0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

static void sha256_round(uint32_t* h, const uint8_t* block)
{
	uint32_t w[64], v[8];
	for (int i = 0; i < 16; i++)
		w[i] = big(block + 4 * i);
	for (int i = 16; i < 64; i++)
	{
		uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
		uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
		w[i] = w[i - 16] + s0 + w[i - 7] + s1;
	}
	memcpy(v, h, sizeof(v));
	for (int i = 0; i < 64; i++)
	{
		uint32_t s1 = ror(v[4], 6) ^ ror(v[4], 11) ^ ror(v[4], 25);
		uint32_t choice = (v[4] & v[5]) ^ (~v[4] & v[6]);
		uint32_t t1 = v[7] + s1 + choice + sha256_constants[i] + w[i];
		uint32_t s0 = ror(v[0], 2) ^ ror(v[0], 13) ^ ror(v[0], 22);
		uint32_t majority = (v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]);
		uint32_t t2 = s0 + majority;
		v[7] = v[6];
		v[6] = v[5];
		v[5] = v[4];
		v[4] = v[3] + t1;
		v[3] = v[2];
		v[2] = v[1];
		v[1] = v[0];
		v[0] = t1 + t2;
	}
	for (int i = 0; i < 8; i++)
		h[i] += v[i];
}

// The same with the processor's own instructions for it, some ten times as fast: each page of each program and library is hashed
// once a boot (applehost.c, code signatures).
#include <arm_neon.h>
__attribute__((target("sha2"))) static void sha256_round_by_processor(uint32_t* h, const uint8_t* block)
{
	uint32x4_t abcd = vld1q_u32(h), efgh = vld1q_u32(h + 4), was_abcd = abcd, was_efgh = efgh, w[4];
	for (int i = 0; i < 4; i++)
		w[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(block + 16 * i)));
	for (int i = 0; i < 16; i++)
	{
		uint32x4_t sum = vaddq_u32(w[i % 4], vld1q_u32(sha256_constants + 4 * i)), before = abcd;
		abcd = vsha256hq_u32(abcd, efgh, sum);
		efgh = vsha256h2q_u32(efgh, before, sum);
		if (i < 12)
			w[i % 4] = vsha256su1q_u32(vsha256su0q_u32(w[i % 4], w[(i + 1) % 4]), w[(i + 2) % 4], w[(i + 3) % 4]);
	}
	vst1q_u32(h, vaddq_u32(abcd, was_abcd));
	vst1q_u32(h + 4, vaddq_u32(efgh, was_efgh));
}

static bool processor_has_sha256(void)
{
	static int answer; // (Linux answers this register to programs)
	if (!answer)
	{
		uint64_t features;
		__asm__("mrs %0, id_aa64isar0_el1" : "=r"(features));
		answer = (features >> 12 & 15) ? 1 : 2;
	}
	return answer == 1;
}

unsigned char* CC_SHA256(const void* data, uint32_t length, unsigned char* digest)
{
	uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	blocks(data, length, h, processor_has_sha256() ? sha256_round_by_processor : sha256_round);
	for (int i = 0; i < 32; i++)
		digest[i] = (uint8_t) (h[i / 4] >> (24 - 8 * (i % 4)));
	return digest;
}

// ---- the start: mldr jumps here, on the stack it made (the image's address, argc, the arguments, the environment
// and the apple strings). What Darling's dyld and its libSystem's initializer did for the emulation: its functions
// of the C library (the allocator), then its own start (__libkernel_init: the server's socket from the apple
// strings, the task's ports, the signal handlers).

struct libkernel_functions
{
	unsigned long version;
	void* (*dlsym)(void*, const char*);
	void* (*malloc)(size_t);
	void (*free)(void*);
	void* (*realloc)(void*, size_t);
	void (*pthread_exit_if_canceled)(int);
	void* reserved[5];
	void (*pthread_clear_qos_tsd)(unsigned);
	int (*pthread_current_stack_contains_np)(const void*, size_t);
	// (Darling's own follow, which only its libSystem gives, at version 4: this is version 2, "a libSystem not
	// Darling's", for which the emulation reads mldr's apple strings itself)
	void* darling[6];
};

static void not_canceled(int error) {}

// What the emulation looks up by name in "the libSystem" (dlsym): the thread starter for its own threads
// (applehost.c), and its own libkqueue's entries under the names it has for a libSystem that is not Darling's. They
// must be found: the emulation's other way to its libkqueue is a call through a declaration with "..." for
// arguments, which on arm64 puts them on the stack, where libkqueue does not look (kevent64 got a count of changes
// of whatever was in a register: "invalid argument", and launchd stopped at its first event).
extern int applehost_pthread_create(void** thread, const void* attributes, void* (*function)(void*), void* argument);
extern void __darling_sim_kqueue_impl(void), __darling_sim_kevent_impl(void), __darling_sim_kevent64_impl(void), __darling_sim_kqueue_close(void),
	__darling_sim_kqueue_closed_fd(void), __darling_sim_kqueue_dup(void), __darling_sim_kqueue_atfork_child(void),
	__darling_sim_kqueue_register_listen(void), __darling_sim_kqueue_socket_changed(void);

static void* find(void* handle, const char* name)
{
	static const struct { const char* name; void* function; } known[] = {
		{ "pthread_create", applehost_pthread_create },
		{ "__darling_sim_kqueue_impl", __darling_sim_kqueue_impl },
		{ "__darling_sim_kevent_impl", __darling_sim_kevent_impl },
		{ "__darling_sim_kevent64_impl", __darling_sim_kevent64_impl },
		{ "__darling_sim_kqueue_close", __darling_sim_kqueue_close },
		{ "__darling_sim_kqueue_closed_fd", __darling_sim_kqueue_closed_fd },
		{ "__darling_sim_kqueue_dup", __darling_sim_kqueue_dup },
		{ "__darling_sim_kqueue_atfork_child", __darling_sim_kqueue_atfork_child },
		{ "__darling_sim_kqueue_register_listen", __darling_sim_kqueue_register_listen },
		{ "__darling_sim_kqueue_socket_changed", __darling_sim_kqueue_socket_changed },
	};
	for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++)
		if (strcmp(name, known[i].name) == 0)
			return known[i].function;
	return NULL;
}

// (the emulation's own memcmp, strlen and the rest go through a table that libplatform filled in)
static const struct
{
	unsigned long version;
	void (*bzero)(void*, size_t);
	void* (*memchr)(const void*, int, size_t);
	int (*memcmp)(const void*, const void*, size_t);
	void* (*memmove)(void*, const void*, size_t);
	void* (*memccpy)(void*, const void*, int, size_t);
	void* (*memset)(void*, int, size_t);
	char* (*strchr)(const char*, int);
	int (*strcmp)(const char*, const char*);
	char* (*strcpy)(char*, const char*);
	size_t (*strlcat)(char*, const char*, size_t);
	size_t (*strlcpy)(char*, const char*, size_t);
	size_t (*strlen)(const char*);
	int (*strncmp)(const char*, const char*, size_t);
	char* (*strncpy)(char*, const char*, size_t);
	size_t (*strnlen)(const char*, size_t);
	char* (*strstr)(const char*, const char*);
} strings = { 1, bzero, memchr, memcmp, memmove, memccpy, memset, strchr, strcmp, strcpy, strlcat, strlcpy, strlen, strncmp, strncpy, strnlen, strstr };
extern void __libkernel_platform_init(const void* strings);

static const struct libkernel_functions functions = { .version = 2, .dlsym = find, .malloc = malloc, .free = free, .realloc = realloc,
	.pthread_exit_if_canceled = not_canceled };

extern void __libkernel_init(const struct libkernel_functions* functions, const char** envp, const char** apple, const void* vars);
extern int main(int argc, const char** argv, const char** envp, const char** apple);

void applehost_start(uint64_t* sp)
{
	int argc = (int) sp[1];
	const char** argv = (const char**) &sp[2];
	const char** envp = argv + argc + 1;
	const char** apple = envp;
	while (*apple)
		apple++;
	apple++;
	environment = envp;
	lock_process = (int) linux_call(0, 0, 0, 0, 0, 0, LINUX_NR_getpid);
	__libkernel_platform_init(&strings);
	__libkernel_init(&functions, envp, apple, NULL);
	_exit(main(argc, argv, envp, apple));
}

__asm__(".globl start\n"
	".p2align 2\n"
	"start:\n"
	"	mov x0, sp\n"
	"	and x16, x0, #0xfffffffffffffff0\n" // (the stack as mldr leaves it is not aligned for a call)
	"	mov sp, x16\n"
	"	mov x29, #0\n"
	"	mov x30, #0\n"
	"	b _applehost_start\n");
