// What getattrlist says of a file's extended common attributes (FSOPT_ATTR_CMN_EXTENDED), one at a time: which
// come back, and their first bytes. On APFS every one from 0x4 to 0x1000 comes back (0x100 the clone ID, a file's
// own number unless it is a clone; 0x1000 how many files share its content, 1). CoreFoundation gives no
// NSURLFileContentIdentifierKey unless all it asked for comes back.
//   cc -o extended-attributes extended-attributes.c && ./extended-attributes <path>
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/attr.h>
#include <sys/vnode.h>

int main(int argc, char** argv)
{
	const char* path = argc > 1 ? argv[1] : "/etc/hosts";
	for (uint32_t bit = 0x4; bit <= 0x4000; bit <<= 1)
	{
		struct attrlist list = { .bitmapcount = ATTR_BIT_MAP_COUNT, .commonattr = ATTR_CMN_RETURNED_ATTRS, .forkattr = bit };
		struct { uint32_t length; attribute_set_t returned; uint8_t rest[1024]; } __attribute__((packed)) out;
		memset(&out, 0, sizeof(out));
		int r = getattrlist(path, &list, &out, sizeof(out), FSOPT_ATTR_CMN_EXTENDED);
		printf("0x%04x: %d length %u returned fork 0x%x value %016llx %08x\n", bit, r, out.length, out.returned.forkattr,
			*(unsigned long long*) out.rest, *(uint32_t*) (out.rest + 8));
	}
	return 0;
}
