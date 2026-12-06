// dscbake: makes a macOS dyld shared cache mappable by a Linux process as it is.
//
//   dscbake <dir of dyld_shared_cache_arm64e and its subcaches> <output dir>
//
// On a Mac the kernel maps the cache and fixes its pages up as they are paged in: every pointer in its data is stored
// as a link of a chain (the cache's slide info), to be replaced by the address it names plus the cache's slide, signed
// where arm64e wants it signed. Here that is done once, ahead of time, for a cache that is never slid and whose
// pointers are never signed (the processes run with pointer authentication's keys off, so signing and
// authenticating leave a pointer as it is). The result is plain files: every process maps them at the cache's own
// address, shared and from the page cache.
//
// Code in the cache reads the thread's TSD base from TPIDRRO_EL0, which only a kernel can set and Linux leaves zero.
// Each such read becomes a read of TPIDR_EL0, which the loader points at the Darwin thread's TSD while Apple's code
// runs. Apple's own reads of TPIDR_EL0 (the CPU number, in its low bits) become "CPU 0".
//
// System calls without a trap. Apple's code asks the kernel with `svc #0x80`, which under Linux's seccomp is a signal
// (SIGSYS) that applehost's handler answers: the signal's frame, the handler, a sigreturn, 0.8 us for a getppid that
// takes a Mac 0.09. The calls of libsystem_kernel's own stubs, which is nearly all of them, have one shape:
//     mov x16, #number ; svc #0x80 ; b.lo ...
// Each such svc becomes a branch to an island of its own (two instructions: its index, and a branch to the code
// they share), in a file of its own that is mapped just below the cache, direct.bin: the shared code saves the
// registers as a signal's frame has them (applehost.c, struct linux_mcontext), calls applehost's handler through a
// pointer in the page before it, and goes back to the stub with the answer in x0, x1 and the carry flag, as the
// kernel leaves them. When the handler is not there (the pointer is 0) or says the call is not one it takes this
// way, the code makes the svc itself with every register as it was, and the trap serves it as before. x17 is the
// one register that does not come back as it was: the stubs do not use it.
//
// Written beside the files: map.txt, a line per mapping (file, file offset, address, size, initial and maximum
// protection, flags), and the cache's header facts the loader needs.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// dyld's cache format (dyld_cache_format.h), the fields used here
struct cache_header
{
	char magic[16];
	uint32_t mappingOffset, mappingCount;
	uint32_t imagesOffsetOld, imagesCountOld;
	uint64_t dyldBaseAddress;
	uint64_t codeSignatureOffset, codeSignatureSize;
	uint64_t slideInfoOffsetUnused, slideInfoSizeUnused;
	uint64_t localSymbolsOffset, localSymbolsSize;
	uint8_t uuid[16];
	uint64_t cacheType;
	uint32_t branchPoolsOffset, branchPoolsCount;
	uint64_t dyldInCacheMH, dyldInCacheEntry;
	uint64_t imagesTextOffset, imagesTextCount;
	uint64_t patchInfoAddr, patchInfoSize;
	uint64_t otherImageGroupAddrUnused, otherImageGroupSizeUnused;
	uint64_t progClosuresAddr, progClosuresSize;
	uint64_t progClosuresTrieAddr, progClosuresTrieSize;
	uint32_t platform, flags;
	uint64_t sharedRegionStart, sharedRegionSize, maxSlide;
	uint64_t dylibsImageArrayAddr, dylibsImageArraySize;
	uint64_t dylibsTrieAddr, dylibsTrieSize;
	uint64_t otherImageArrayAddr, otherImageArraySize;
	uint64_t otherTrieAddr, otherTrieSize;
	uint32_t mappingWithSlideOffset, mappingWithSlideCount;
	uint64_t dylibsPBLStateArrayAddrUnused, dylibsPBLSetAddr;
	uint64_t programsPBLSetPoolAddr, programsPBLSetPoolSize;
	uint64_t programTrieAddr;
	uint32_t programTrieSize, osVersion;
	uint32_t altPlatform, altOsVersion;
	uint64_t swiftOptsOffset, swiftOptsSize;
	uint32_t subCacheArrayOffset, subCacheArrayCount;
	uint8_t symbolFileUUID[16];
	uint64_t rosettaReadOnlyAddr, rosettaReadOnlySize, rosettaReadWriteAddr, rosettaReadWriteSize;
	uint32_t imagesOffset, imagesCount;
	uint32_t cacheSubType;
	uint64_t objcOptsOffset, objcOptsSize;
	uint64_t cacheAtlasOffset, cacheAtlasSize;
	uint64_t dynamicDataOffset, dynamicDataMaxSize;
};

struct mapping_and_slide
{
	uint64_t address, size, fileOffset, slideInfoFileOffset, slideInfoFileSize, flags;
	uint32_t maxProt, initProt;
};

struct subcache_entry
{
	uint8_t uuid[16];
	uint64_t cacheVMOffset;
	char fileSuffix[32];
};

struct slide_info3
{
	uint32_t version, page_size, page_starts_count;
	uint64_t auth_value_add;
	uint16_t page_starts[];
};

struct slide_info5
{
	uint32_t version, page_size, page_starts_count;
	uint64_t value_add;
	uint16_t page_starts[];
};

#define NO_REBASE 0xFFFF

static uint64_t n_pointers, n_auth, n_tsd, n_cpu, n_svc, n_sections;
static FILE* map_out;

static void die(const char* what, const char* arg)
{
	fprintf(stderr, "dscbake: %s %s: %s\n", what, arg, strerror(errno));
	exit(1);
}

// the pointers of one mapping, by its slide info: each page's chain, every link replaced by its target
static void fix_pointers(uint8_t* file, const struct mapping_and_slide* m, const char* name)
{
	uint32_t version = *(uint32_t*) (file + m->slideInfoFileOffset);
	uint8_t* data = file + m->fileOffset;
	if (version == 5)
	{
		const struct slide_info5* s = (const struct slide_info5*) (file + m->slideInfoFileOffset);
		for (uint32_t i = 0; i < s->page_starts_count; i++)
		{
			uint16_t start = s->page_starts[i];
			if (start == NO_REBASE)
				continue;
			uint8_t* loc = data + (uint64_t) i * s->page_size;
			uint64_t delta = start;
			do
			{
				loc += delta;
				uint64_t raw;
				memcpy(&raw, loc, 8);
				delta = ((raw >> 52) & 0x7ff) * 8;
				uint64_t value = s->value_add + (raw & 0x3ffffffffULL);
				if (raw >> 63)
					n_auth++; // signed on a Mac; with the keys off, the address alone
				else
					value |= ((raw >> 34) & 0xff) << 56;
				memcpy(loc, &value, 8);
				n_pointers++;
			} while (delta != 0);
		}
	}
	else if (version == 3)
	{
		const struct slide_info3* s = (const struct slide_info3*) (file + m->slideInfoFileOffset);
		for (uint32_t i = 0; i < s->page_starts_count; i++)
		{
			uint16_t start = s->page_starts[i];
			if (start == NO_REBASE)
				continue;
			uint8_t* loc = data + (uint64_t) i * s->page_size;
			uint64_t delta = start;
			do
			{
				loc += delta;
				uint64_t raw;
				memcpy(&raw, loc, 8);
				delta = ((raw >> 51) & 0x7ff) * 8;
				uint64_t value;
				if (raw >> 63)
				{
					value = s->auth_value_add + (raw & 0xffffffffULL);
					n_auth++;
				}
				else
				{
					uint64_t v51 = raw & 0x7ffffffffffffULL;
					value = ((v51 << 13) & 0xff00000000000000ULL) | (v51 & 0x7ffffffffffULL);
				}
				memcpy(loc, &value, 8);
				n_pointers++;
			} while (delta != 0);
		}
	}
	else
	{
		fprintf(stderr, "dscbake: %s: slide info version %u is not handled\n", name, version);
		exit(1);
	}
}

// Every mapping of every file, to find an address's bytes
struct mapped
{
	uint64_t address, size;
	uint8_t* bytes;
};
// The code the islands share (see above). x17: the site's index. The frame: struct linux_mcontext (fault address,
// x0-x30, sp, pc, pstate: 280 bytes), then q0-q31 at 288, fpsr and fpcr at 800.
__asm__(
"	.text\n"
"	.balign 16\n"
"	.globl direct_code, direct_code_end, direct_table_address\n"
".macro direct_registers op\n"
"	\\op x2, x3, [sp, #24]\n	\\op x4, x5, [sp, #40]\n	\\op x6, x7, [sp, #56]\n	\\op x8, x9, [sp, #72]\n"
"	\\op x10, x11, [sp, #88]\n	\\op x12, x13, [sp, #104]\n	\\op x14, x15, [sp, #120]\n"
"	\\op x18, x19, [sp, #152]\n	\\op x20, x21, [sp, #168]\n	\\op x22, x23, [sp, #184]\n	\\op x24, x25, [sp, #200]\n"
"	\\op x26, x27, [sp, #216]\n	\\op x28, x29, [sp, #232]\n"
"	\\op q0, q1, [sp, #288]\n	\\op q2, q3, [sp, #320]\n	\\op q4, q5, [sp, #352]\n	\\op q6, q7, [sp, #384]\n"
"	\\op q8, q9, [sp, #416]\n	\\op q10, q11, [sp, #448]\n	\\op q12, q13, [sp, #480]\n	\\op q14, q15, [sp, #512]\n"
"	\\op q16, q17, [sp, #544]\n	\\op q18, q19, [sp, #576]\n	\\op q20, q21, [sp, #608]\n	\\op q22, q23, [sp, #640]\n"
"	\\op q24, q25, [sp, #672]\n	\\op q26, q27, [sp, #704]\n	\\op q28, q29, [sp, #736]\n	\\op q30, q31, [sp, #768]\n"
".endm\n"
".macro direct_back\n"
"	ldr x9, [sp, #800]\n	ldr x10, [sp, #808]\n	msr fpsr, x9\n	msr fpcr, x10\n"
"	ldr x9, [sp, #272]\n	msr nzcv, x9\n"
"	ldr x17, [sp, #264]\n"
"	direct_registers ldp\n"
"	ldp x0, x1, [sp, #8]\n	ldr x16, [sp, #136]\n	ldr x30, [sp, #248]\n"
"	add sp, sp, #832\n"
".endm\n"
"direct_code:\n"
"	sub sp, sp, #832\n"
"	stp x0, x1, [sp, #8]\n	stp x16, x17, [sp, #136]\n	str x30, [sp, #248]\n"
"	direct_registers stp\n"
"	str xzr, [sp]\n"
"	add x9, sp, #832\n	str x9, [sp, #256]\n"
"	ldr x9, direct_table_address\n	ldr x9, [x9, x17, lsl #3]\n	str x9, [sp, #264]\n"
"	mrs x9, nzcv\n	str x9, [sp, #272]\n"
"	mrs x9, fpsr\n	mrs x10, fpcr\n	str x9, [sp, #800]\n	str x10, [sp, #808]\n"
"	adr x9, direct_code\n	ldur x16, [x9, #-8]\n"
"	cbz x16, 1f\n"
"	mov x0, sp\n	blr x16\n"
"	cbnz x0, 1f\n"
"	direct_back\n"
"	br x17\n"
"1:	direct_back\n"
"	svc #0x80\n"
"	br x17\n"
"	.balign 8\n"
"direct_table_address:\n"
"	.quad 0\n"
"direct_code_end:\n"
);
extern const uint8_t direct_code[], direct_code_end[], direct_table_address[];

// the svc of each stub to be redirected: where it is in the files, and its address
static struct { uint32_t* word; uint64_t address; } direct_sites[8192];
static int n_direct;
static uint64_t direct_limit; // sites below this address are within a branch of the islands

static struct mapped mapped[1024];
static int n_mapped;

static uint8_t* at(uint64_t address, uint64_t size)
{
	for (int i = 0; i < n_mapped; i++)
		if (address >= mapped[i].address && address + size <= mapped[i].address + mapped[i].size)
			return mapped[i].bytes + (address - mapped[i].address);
	return NULL;
}

// the system registers code reads, in one section of instructions
static void fix_code(uint32_t* words, uint64_t count, uint64_t address)
{
	for (uint64_t i = 0; i < count; i++)
	{
		uint32_t w = words[i];
		if ((w & ~0x1fu) == 0xd53bd060) // mrs xN, tpidrro_el0 -> mrs xN, tpidr_el0
		{
			words[i] = 0xd53bd040 | (w & 0x1f);
			n_tsd++;
		}
		else if ((w & ~0x1fu) == 0xd53bd040) // mrs xN, tpidr_el0 -> mov xN, #0
		{
			words[i] = 0xd2800000 | (w & 0x1f);
			n_cpu++;
		}
		else if (w == 0xd4001001) // svc #0x80
		{
			n_svc++;
			// mov x16, #number (or w16) before it, b.lo after it: a stub of libsystem_kernel's
			if (i > 0 && i + 1 < count && ((words[i - 1] & 0xffe0001f) == 0xd2800010 || (words[i - 1] & 0xffe0001f) == 0x52800010)
				&& (words[i + 1] & 0xff00001f) == 0x54000003 && address + i * 4 < direct_limit && n_direct < 8192)
			{
				direct_sites[n_direct].word = &words[i];
				direct_sites[n_direct++].address = address + i * 4;
			}
		}
	}
}

// an image's sections of instructions (only those: the same bits in a constant are not an instruction)
static void fix_image(uint64_t address)
{
	const uint32_t* mh = (const uint32_t*) at(address, 32);
	if (!mh || mh[0] != 0xfeedfacf)
	{
		fprintf(stderr, "dscbake: no image at 0x%llx\n", (unsigned long long) address);
		exit(1);
	}
	uint32_t ncmds = mh[4], sizeofcmds = mh[5];
	const uint8_t* cmd = at(address + 32, sizeofcmds);
	for (uint32_t i = 0; cmd && i < ncmds; i++)
	{
		uint32_t type, size;
		memcpy(&type, cmd, 4);
		memcpy(&size, cmd + 4, 4);
		if (type == 0x19) // LC_SEGMENT_64
		{
			uint32_t nsects;
			memcpy(&nsects, cmd + 64, 4);
			for (uint32_t j = 0; j < nsects; j++)
			{
				const uint8_t* sect = cmd + 72 + j * 80;
				uint64_t addr, sz;
				uint32_t flags;
				memcpy(&addr, sect + 32, 8);
				memcpy(&sz, sect + 40, 8);
				memcpy(&flags, sect + 64, 4);
				if (!(flags & 0x80000400)) // S_ATTR_PURE_INSTRUCTIONS | S_ATTR_SOME_INSTRUCTIONS
					continue;
				uint8_t* bytes = at(addr, sz);
				if (!bytes)
				{
					fprintf(stderr, "dscbake: image 0x%llx: section %.16s is not mapped\n", (unsigned long long) address, (const char*) sect);
					exit(1);
				}
				fix_code((uint32_t*) bytes, sz / 4, addr);
				n_sections++;
			}
		}
		cmd += size;
	}
}

static uint8_t* bake_file(const char* in_dir, const char* out_dir, const char* name, size_t* size_out)
{
	char in[4096], out[4096];
	snprintf(in, sizeof(in), "%s/%s", in_dir, name);
	snprintf(out, sizeof(out), "%s/%s", out_dir, name);
	int ifd = open(in, O_RDONLY);
	if (ifd < 0)
		die("cannot open", in);
	struct stat st;
	fstat(ifd, &st);
	int ofd = open(out, O_RDWR | O_CREAT | O_TRUNC, 0644);
	if (ofd < 0)
		die("cannot create", out);
	off_t off = 0;
	while (off < st.st_size)
	{
		ssize_t n = copy_file_range(ifd, &off, ofd, NULL, st.st_size - off, 0);
		if (n <= 0)
			die("cannot copy", in);
	}
	close(ifd);
	uint8_t* file = mmap(NULL, st.st_size, PROT_READ | PROT_WRITE, MAP_SHARED, ofd, 0);
	if (file == MAP_FAILED)
		die("cannot map", out);
	close(ofd);
	const struct cache_header* h = (const struct cache_header*) file;
	if (memcmp(h->magic, "dyld_v1 ", 8) != 0)
	{
		fprintf(stderr, "dscbake: %s is not a dyld cache\n", in);
		exit(1);
	}
	const struct mapping_and_slide* maps = (const struct mapping_and_slide*) (file + h->mappingWithSlideOffset);
	for (uint32_t i = 0; i < h->mappingWithSlideCount; i++)
	{
		const struct mapping_and_slide* m = &maps[i];
		if (m->slideInfoFileSize != 0)
			fix_pointers(file, m, name);
		mapped[n_mapped++] = (struct mapped) { m->address, m->size, file + m->fileOffset };
		fprintf(map_out, "map %s 0x%llx 0x%llx 0x%llx %u %u 0x%llx\n", name, (unsigned long long) m->fileOffset,
				(unsigned long long) m->address, (unsigned long long) m->size, m->initProt, m->maxProt,
				(unsigned long long) m->flags);
	}
	*size_out = st.st_size;
	return file;
}

int main(int argc, char** argv)
{
	if (argc != 3)
	{
		fprintf(stderr, "usage: dscbake <cache dir> <output dir>\n");
		return 2;
	}
	const char* main_name = "dyld_shared_cache_arm64e";
	char path[4096];
	mkdir(argv[2], 0755);
	snprintf(path, sizeof(path), "%s/map.txt", argv[2]);
	map_out = fopen(path, "w");
	if (!map_out)
		die("cannot create", path);
	size_t size;
	uint8_t* file = bake_file(argv[1], argv[2], main_name, &size);
	const struct cache_header* h = (const struct cache_header*) file;
	fprintf(map_out, "base 0x%llx\nsize 0x%llx\ndyld_mh 0x%llx\ndyld_entry 0x%llx\ndynamic 0x%llx 0x%llx\n",
			(unsigned long long) h->sharedRegionStart, (unsigned long long) h->sharedRegionSize,
			(unsigned long long) h->dyldInCacheMH, (unsigned long long) h->dyldInCacheEntry,
			(unsigned long long) (h->sharedRegionStart + h->dynamicDataOffset), (unsigned long long) h->dynamicDataMaxSize);
	static uint8_t* subs_bytes[512];
	static size_t subs_size[512];
	const struct subcache_entry* subs = (const struct subcache_entry*) (file + h->subCacheArrayOffset);
	for (uint32_t i = 0; i < h->subCacheArrayCount; i++)
	{
		char name[128];
		snprintf(name, sizeof(name), "%s%.32s", main_name, subs[i].fileSuffix);
		subs_bytes[i] = bake_file(argv[1], argv[2], name, &subs_size[i]);
	}
	direct_limit = h->sharedRegionStart + (100ull << 20); // (a branch reaches 128 MB)
	const uint64_t* images = (const uint64_t*) (file + h->imagesOffset); // dyld_cache_image_info: 32 bytes, the address first
	int dyld_listed = 0;
	for (uint32_t i = 0; i < h->imagesCount; i++)
	{
		fix_image(images[i * 4]);
		dyld_listed |= images[i * 4] == h->dyldInCacheMH;
	}
	if (h->dyldInCacheMH && !dyld_listed)
		fix_image(h->dyldInCacheMH);
	// direct.bin: the shared code, an island for each site, the sites' return addresses; mapped below the cache
	if (n_direct)
	{
		const uint64_t code_size = (uint64_t) (direct_code_end - direct_code);
		const uint64_t table_offset = (code_size + n_direct * 8ull + 15) & ~15ull;
		const uint64_t region_size = (table_offset + n_direct * 8ull + 0x3fff) & ~0x3fffull;
		const uint64_t region = h->sharedRegionStart - region_size;
		uint8_t* bytes = calloc(1, region_size);
		memcpy(bytes, direct_code, code_size);
		const uint64_t table = region + table_offset;
		memcpy(bytes + (direct_table_address - direct_code), &table, 8);
		for (int i = 0; i < n_direct; i++)
		{
			const uint64_t island = region + code_size + i * 8ull, back = direct_sites[i].address + 4;
			const uint32_t code[2] = { 0x52800011u | ((uint32_t) i << 5) /* mov w17, #i */,
				0x14000000u | (uint32_t) (((region - (island + 4)) >> 2) & 0x3ffffff) /* b direct_code */ };
			memcpy(bytes + code_size + i * 8ull, code, 8);
			memcpy(bytes + table_offset + i * 8ull, &back, 8);
			*direct_sites[i].word = 0x14000000u | (uint32_t) (((island - direct_sites[i].address) >> 2) & 0x3ffffff); // b island
		}
		snprintf(path, sizeof(path), "%s/direct.bin", argv[2]);
		FILE* out = fopen(path, "w");
		if (!out || fwrite(bytes, 1, region_size, out) != region_size || fclose(out) != 0)
			die("cannot write", path);
		// (the page before it is applehost's: the handler's address is its last word)
		fprintf(map_out, "direct 0x%llx\nmap direct.bin 0x0 0x%llx 0x%llx 5 5 0x0\n", (unsigned long long) region, (unsigned long long) region,
				(unsigned long long) region_size);
	}
	for (uint32_t i = 0; i < h->subCacheArrayCount; i++)
		if (msync(subs_bytes[i], subs_size[i], MS_SYNC) != 0)
			die("cannot write", "a subcache");
	if (msync(file, size, MS_SYNC) != 0)
		die("cannot write", main_name);
	fclose(map_out);
	printf("%u files, %u images (%llu sections of code): %llu pointers (%llu of them signed on a Mac), %llu TSD reads, %llu CPU number reads, %llu svc (%d of them stubs' calls, made direct)\n",
			h->subCacheArrayCount + 1, h->imagesCount, (unsigned long long) n_sections, (unsigned long long) n_pointers, (unsigned long long) n_auth,
			(unsigned long long) n_tsd, (unsigned long long) n_cpu, (unsigned long long) n_svc, n_direct);
	return 0;
}
