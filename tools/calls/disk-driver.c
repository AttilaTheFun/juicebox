// What the disk images' driver (iokitd's) makes of a program that isn't the DiskImages framework: descriptions with other types and
// sizes, a second connection, a second start, answers to nothing and with other counts. It refuses each, gives no disk to who had
// bad answers, goes on for everybody else, and leaves nothing behind when the program is gone. Not for a Mac: there it is the kernel.
//
//   clang disk-driver.c -o disk-driver -framework IOKit -framework CoreFoundation && ./disk-driver       "ok ..." and 0
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFSerialize.h>
#include <IOKit/IOKitLib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

struct description { uint32_t signature, kind; uint64_t text, length; };
struct request { uint32_t signature, command; uint64_t block, count, tag, buffer, bufferSize; };
struct answer { uint32_t signature, command; uint64_t block, count, tag, buffer, bytes; uint32_t error; } __attribute__((packed));

static int wrong, checks;
static void check(const char* what, long is, long expected)
{
	checks++;
	if (is == expected)
		return;
	wrong++;
	printf("WRONG %s: 0x%lx, expected 0x%lx\n", what, is, expected);
}

static io_connect_t controller;
static uint32_t unit;

static kern_return_t describe(const char* text)
{
	struct description of = { 0xbeeffeed, 1, (uint64_t) text, strlen(text) + 1 };
	size_t size = sizeof(unit);
	return IOConnectCallStructMethod(controller, 0, &of, sizeof(of), &unit, &size);
}

static kern_return_t drive(const char* size, const char* count, const char* more)
{
	char text[1024];
	snprintf(text, sizeof(text), "<dict><key>blocksize</key>%s<key>blockcount</key>%s<key>autodiskmount</key><false/>%s</dict>", size, count, more);
	return describe(text);
}

#define READ_ONLY "<key>write-protected</key><true/>"
#define SIZE "<integer size=\"64\">512</integer>"

static int drives(void)
{
	io_iterator_t all;
	io_object_t one;
	int count = 0;
	IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOHDIXHDDriveOutKernel"), &all);
	for (; (one = IOIteratorNext(all)); IOObjectRelease(one))
		count++;
	IOObjectRelease(all);
	return count;
}

// the drive just made (the highest unit)
static io_service_t newest(void)
{
	io_iterator_t all;
	io_object_t one, found = 0;
	IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOHDIXHDDriveOutKernel"), &all);
	while ((one = IOIteratorNext(all)))
	{
		CFNumberRef number = IORegistryEntryCreateCFProperty(one, CFSTR("IOUnit"), NULL, 0);
		int64_t is = -1;
		if (number)
			CFNumberGetValue(number, kCFNumberSInt64Type, &is), CFRelease(number);
		if (is == unit)
			found = one;
		else
			IOObjectRelease(one);
	}
	IOObjectRelease(all);
	return found;
}

static uint8_t blocks[1 << 20];

static kern_return_t next(io_connect_t to, struct request* got)
{
	struct request ask = { 'DIqs', 0, 0, 0, 0, (uint64_t) blocks, sizeof(blocks) };
	size_t size = sizeof(*got);
	return IOConnectCallStructMethod(to, 1, &ask, sizeof(ask), got, &size);
}

static kern_return_t reply(io_connect_t to, uint64_t block, uint64_t count, uint64_t buffer, uint64_t bytes)
{
	struct answer answer = { 'DIpy', 1, block, count, 0, buffer, bytes, 0 };
	return IOConnectCallStructMethod(to, 2, &answer, sizeof(answer), NULL, NULL);
}

// a drive with a connection that was started, of 4096 blocks
static io_connect_t started(io_service_t* service)
{
	io_connect_t to = 0;
	check("a good description", drive(SIZE, "<integer size=\"64\">4096</integer>", READ_ONLY), 0);
	*service = newest();
	check("its drive is there", *service != 0, 1);
	check("a connection to it", IOServiceOpen(*service, mach_task_self(), 0, &to), 0);
	check("the start", IOConnectCallStructMethod(to, 0, NULL, 0, NULL, NULL), 0);
	return to;
}

static bool disk_appears(int before)
{
	for (int i = 0; i < 10; i++, usleep(50000))
	{
		io_iterator_t all;
		io_object_t one;
		int count = 0;
		IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOMedia"), &all);
		for (; (one = IOIteratorNext(all)); IOObjectRelease(one))
			count++;
		IOObjectRelease(all);
		if (count > before)
			return true;
	}
	return false;
}

static int media(void)
{
	io_iterator_t all;
	io_object_t one;
	int count = 0;
	IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("IOMedia"), &all);
	for (; (one = IOIteratorNext(all)); IOObjectRelease(one))
		count++;
	IOObjectRelease(all);
	return count;
}

static void hear(void* nothing, io_service_t service, uint32_t what, void* more) {}

int main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("IOHDIXController")), one;
	check("the controller is there", service != 0, 1);
	check("a connection to it", IOServiceOpen(service, mach_task_self(), 0, &controller), 0);
	const int before = drives(), disks = media();

	// (the child below: a drive, and no connection to it)
	if (argc == 2)
	{
		drive(SIZE, "<integer size=\"64\">4096</integer>", READ_ONLY);
		_exit(drives() == before + 1 ? 0 : 1);
	}

	const long bad = kIOReturnBadArgument, unsupported = kIOReturnUnsupported;
	check("no property list", describe("hello"), bad);
	check("no dictionary", describe("<array></array>"), bad);
	check("text for the size of a block", drive("<string>512</string>", SIZE, READ_ONLY), bad);
	check("text for the number of blocks", drive(SIZE, "<string>4096</string>", READ_ONLY), bad);
	check("an array for the number of blocks", drive(SIZE, "<array></array>", READ_ONLY), bad);
	check("text for read-only", drive(SIZE, SIZE, "<key>write-protected</key><string>yes</string>"), bad);
	check("a number for the image's type", drive(SIZE, SIZE, READ_ONLY "<key>image-type</key>" SIZE), bad);
	check("a number for the image's path", drive(SIZE, SIZE, READ_ONLY "<key>image-path</key>" SIZE), bad);
	check("no size of a block", describe("<dict>" READ_ONLY "<key>blockcount</key>" SIZE "</dict>"), unsupported);
	check("blocks of 3 bytes", drive("<integer size=\"64\">3</integer>", SIZE, READ_ONLY), unsupported);
	check("blocks of 2^32 + 512 bytes", drive("<integer size=\"64\">4294967808</integer>", SIZE, READ_ONLY), unsupported);
	check("2^63 blocks", drive(SIZE, "<integer size=\"64\">0x8000000000000000</integer>", READ_ONLY), unsupported);
	check("2^55 blocks", drive(SIZE, "<integer size=\"64\">0x80000000000000</integer>", READ_ONLY), unsupported);
	check("a disk to write to", drive(SIZE, SIZE, ""), unsupported);
	struct description far = { 0xbeeffeed, 1, 0x10, 100 }, large = { 0xbeeffeed, 1, (uint64_t) blocks, 1ull << 40 };
	size_t size = 4;
	check("a description at a bad address", IOConnectCallStructMethod(controller, 0, &far, sizeof(far), &unit, &size), bad);
	check("a description of 2^40 bytes", IOConnectCallStructMethod(controller, 0, &large, sizeof(large), &unit, &size), bad);
	check("no drive of all these", drives(), before);

	// One connection, one start
	struct request got = {};
	io_connect_t to = started(&one), second = 0;
	check("a second connection", IOServiceOpen(one, mach_task_self(), 0, &second), kIOReturnExclusiveAccess);
	check("a second start", IOConnectCallStructMethod(to, 0, NULL, 0, NULL, NULL), kIOReturnExclusiveAccess);
	struct request small = { 'DIqs', 0, 0, 0, 0, (uint64_t) blocks, 100 };
	size = sizeof(got);
	check("a buffer smaller than a block", IOConnectCallStructMethod(to, 1, &small, sizeof(small), &got, &size), bad);
	// Answers to what wasn't asked count for nothing
	reply(to, 0, 4096, (uint64_t) blocks, 4096 * 512);
	check("the first request", next(to, &got), 0);
	check("its first block", got.block, 0);
	check("its blocks", got.count, 2048);
	reply(to, 2048, 2048, (uint64_t) blocks, 2048 * 512);
	check("the same request after an answer to another", next(to, &got), 0);
	check("its block", got.block, 0);
	check("a good answer", reply(to, 0, 2048, (uint64_t) blocks, 2048 * 512), 0);
	reply(to, 0, 2048, (uint64_t) blocks, 2048 * 512); // (once more)
	check("the second request", next(to, &got), 0);
	check("its block", got.block, 2048);
	check("the last answer", reply(to, 2048, 2048, (uint64_t) blocks, 2048 * 512), 0);
	check("the disk is there", disk_appears(disks), 1);
	IOServiceClose(to);
	IOObjectRelease(one);

	// Answers with other counts, lengths and addresses: no disk
	const struct { const char* what; uint64_t count, buffer, bytes; } answers[] = {
		{ "more blocks than there are", 1 << 20, (uint64_t) blocks, 512ull << 20 },
		{ "bytes that don't fit 32 bits", 2048, (uint64_t) blocks, (1ull << 32) + 2048 * 512 },
		{ "a count whose bytes overflow", (1ull << 55) + 2048, (uint64_t) blocks, 2048 * 512 },
		{ "fewer blocks", 1, (uint64_t) blocks, 512 },
		{ "none", 0, (uint64_t) blocks, 0 },
		{ "a bad address", 2048, 0x10, 2048 * 512 },
		{ "an address at the end of all", 2048, ~0ull - 512, 2048 * 512 },
	};
	for (size_t i = 0; i < sizeof(answers) / sizeof(*answers); i++)
	{
		for (int wait = 0; wait < 40 && drives() != before; wait++)
			usleep(50000);
		check("the drive before is gone", drives(), before);
		const int had = media();
		to = started(&one);
		next(to, &got);
		reply(to, 0, answers[i].count, answers[i].buffer, answers[i].bytes);
		// (what it would have been asked next, answered well: it is too late)
		reply(to, 2048, 2048, (uint64_t) blocks, 2048 * 512);
		check(answers[i].what, disk_appears(had), 0);
		IOServiceClose(to);
		IOObjectRelease(one);
	}

	// A drive that goes away while it is watched, and is let go of before the watch is
	IONotificationPortRef port = IONotificationPortCreate(kIOMainPortDefault);
	for (int i = 0; i < 50; i++)
	{
		io_object_t watch = 0;
		drive(SIZE, "<integer size=\"64\">4096</integer>", READ_ONLY);
		one = newest();
		if (IOServiceOpen(one, mach_task_self(), 0, &to) != 0 || IOServiceAddInterestNotification(port, one, kIOGeneralInterest, hear, NULL, &watch) != 0)
			check("a watched drive", i, 50);
		IOServiceClose(to);
		IOObjectRelease(one);
		for (int wait = 0; wait < 40 && drives() != before; wait++)
			usleep(10000);
		IOObjectRelease(watch);
	}
	check("the driver goes on", describe("<array></array>"), bad);

	// Who is gone before it connects leaves no drive
	pid_t child = fork();
	if (child == 0)
	{
		execl(argv[0], argv[0], "child", NULL);
		_exit(2);
	}
	int status = -1;
	waitpid(child, &status, 0);
	check("the child's drive was there", status, 0);
	for (int wait = 0; wait < 60 && drives() != before; wait++)
		usleep(50000);
	check("no drive is left", drives(), before);
	if (wrong == 0)
		printf("ok disk driver: %d checks\n", checks);
	return wrong != 0;
}
