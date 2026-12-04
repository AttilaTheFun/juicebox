// The attributes a volume says it has (ATTR_VOL_ATTRIBUTES): the valid and native sets, with and without
// FSOPT_ATTR_CMN_EXTENDED. The fork word lists the extended common attributes: 0x1ffc on APFS. CoreFoundation
// asks a file for its clone ID (NSURLFileContentIdentifierKey) only when the volume lists it here.
//   cc -o volume-attributes volume-attributes.c && ./volume-attributes <path>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/attr.h>

int main(int argc, char** argv)
{
	const char* path = argc > 1 ? argv[1] : "/";
	for (int extended = 0; extended < 2; extended++)
	{
		struct attrlist list = { .bitmapcount = ATTR_BIT_MAP_COUNT, .volattr = ATTR_VOL_INFO | ATTR_VOL_ATTRIBUTES };
		struct { uint32_t length; vol_attributes_attr_t a; } __attribute__((packed)) out;
		memset(&out, 0, sizeof(out));
		int r = getattrlist(path, &list, &out, sizeof(out), extended ? FSOPT_ATTR_CMN_EXTENDED : 0);
		printf("extended %d: %d length %u valid %08x %08x %08x %08x %08x native %08x %08x %08x %08x %08x\n", extended, r, out.length,
			out.a.validattr.commonattr, out.a.validattr.volattr, out.a.validattr.dirattr, out.a.validattr.fileattr, out.a.validattr.forkattr,
			out.a.nativeattr.commonattr, out.a.nativeattr.volattr, out.a.nativeattr.dirattr, out.a.nativeattr.fileattr, out.a.nativeattr.forkattr);
	}
	return 0;
}
