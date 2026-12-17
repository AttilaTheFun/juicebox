// ajd's request parser: one place for ajd (compiled in macOS with it, beside ajd.c) and for its tests on Linux
// (runtime/Sources/AJDRequest links this header in). Header-only C: no allocation, no I/O.
//
// A request's body (after its u32 length): NUL-terminated strings: the directory, argc (decimal), the arguments, envc
// (decimal), the environment's NAME=value pairs. Every string must end with its NUL inside the body, the counts must be
// decimal digits within their bounds, argc at least 1, and the body must end exactly after the last string: anything
// else is refused whole (nothing is run), never truncated or guessed at.
#ifndef AJD_REQUEST_H
#define AJD_REQUEST_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define AJ_MAX_REQUEST (4u << 20) // a body's bytes
#define AJ_MAX_ARGS 65536         // arguments, and environment entries, each
#define AJ_MAX_DIGITS 7           // a count's digits

struct aj_request {
	const char* directory;
	uint32_t argc;
	const char** argv; // argc + 1 slots, the last NULL: the caller's storage
	uint32_t envc;
	const char** envp; // envc + 1 slots, the last NULL: the caller's storage
};

// The next string at *p in [*p, end): its start, *p moved past its NUL; NULL if no NUL before end.
static inline const char* aj_next_string(const char** p, const char* end)
{
	const char* s = *p;
	if (s >= end)
		return NULL;
	const char* nul = memchr(s, 0, (size_t) (end - s));
	if (!nul)
		return NULL;
	*p = nul + 1;
	return s;
}

// A count: 1 to AJ_MAX_DIGITS decimal digits, at most `limit`; -1 otherwise.
static inline long aj_count(const char* s, long limit)
{
	size_t n = strlen(s);
	if (n == 0 || n > AJ_MAX_DIGITS)
		return -1;
	long v = 0;
	for (size_t i = 0; i < n; i++)
	{
		if (s[i] < '0' || s[i] > '9')
			return -1;
		v = v * 10 + (s[i] - '0');
	}
	return v <= limit ? v : -1;
}

// The counts of a body, without filling anything: 0, with *argc and *envc set, or -1 if the body is refused. (Two
// passes: the caller sizes argv and envp from these, then calls aj_parse.)
static inline int aj_counts(const char* body, uint32_t length, uint32_t* argc, uint32_t* envc)
{
	if (length == 0 || length > AJ_MAX_REQUEST)
		return -1;
	const char* p = body;
	const char* end = body + length;
	if (!aj_next_string(&p, end))
		return -1;
	const char* a = aj_next_string(&p, end);
	long na = a ? aj_count(a, AJ_MAX_ARGS) : -1;
	if (na < 1)
		return -1;
	for (long i = 0; i < na; i++)
		if (!aj_next_string(&p, end))
			return -1;
	const char* e = aj_next_string(&p, end);
	long ne = e ? aj_count(e, AJ_MAX_ARGS) : -1;
	if (ne < 0)
		return -1;
	for (long i = 0; i < ne; i++)
		if (!aj_next_string(&p, end))
			return -1;
	if (p != end)
		return -1; // (bytes after the last string)
	*argc = (uint32_t) na;
	*envc = (uint32_t) ne;
	return 0;
}

// The body parsed into `r`, whose argv and envp hold argc + 1 and envc + 1 slots (from aj_counts): 0, or -1.
static inline int aj_parse(const char* body, uint32_t length, struct aj_request* r)
{
	uint32_t argc, envc;
	if (aj_counts(body, length, &argc, &envc) != 0 || argc != r->argc || envc != r->envc)
		return -1;
	const char* p = body;
	const char* end = body + length;
	r->directory = aj_next_string(&p, end);
	aj_next_string(&p, end);
	for (uint32_t i = 0; i < argc; i++)
		r->argv[i] = aj_next_string(&p, end);
	r->argv[argc] = NULL;
	aj_next_string(&p, end);
	for (uint32_t i = 0; i < envc; i++)
		r->envp[i] = aj_next_string(&p, end);
	r->envp[envc] = NULL;
	return 0;
}

#endif
