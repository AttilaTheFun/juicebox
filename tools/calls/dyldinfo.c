// What task_info(TASK_DYLD_INFO) says of a process (this one, and a child it started) and what the list there holds: the
// dyld_all_image_infos a debugger reads to find a process's images when it attaches.
//   xcrun clang -O1 -o dyldinfo dyldinfo.c && sudo ./dyldinfo        (the child's needs task_for_pid: root on a Mac)
// On a Mac (a Nimbus xcode_27_2 VM, macOS 27.0.1; checked 2026-12-09; the address is the shared cache's, so it moves):
//   self: all_image_info at 0x1ed2a3d60, 368 bytes, format 1
//   self: version 17, 81 images, the array set, dyld's notifier set, its header set, uuid array set (1)
//   self: shared cache set, compact info set (1317 bytes)
//   child: (the same)
//   TASK_DYLD_INFO names dyld's image list (this process and its child): right   (the line added since)
// In the container it answered 0x100000011, and a size that was an address: applehost passed on the first words of
// the list dyld told it of, not where the list is (lldb, attaching, found no images).
#include <mach-o/dyld_images.h>
#include <mach/mach.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

// says what the task's image list holds; 1 when it is one (a version, images, dyld's notifier)
static int show(const char* who, task_t task)
{
	struct task_dyld_info info;
	mach_msg_type_number_t count = TASK_DYLD_INFO_COUNT;
	kern_return_t kr = task_info(task, TASK_DYLD_INFO, (task_info_t) &info, &count);
	if (kr != KERN_SUCCESS)
	{
		printf("%s: task_info %d\n", who, kr);
		return 0;
	}
	printf("%s: all_image_info at 0x%llx, %llu bytes, format %d\n", who, (unsigned long long) info.all_image_info_addr,
		(unsigned long long) info.all_image_info_size, info.all_image_info_format);
	struct dyld_all_image_infos list;
	vm_size_t got = 0;
	kr = vm_read_overwrite(task, info.all_image_info_addr, sizeof(list), (vm_address_t) &list, &got);
	if (kr != KERN_SUCCESS)
	{
		printf("%s: reading it: %d\n", who, kr);
		return 0;
	}
	printf("%s: version %u, %u images, the array %s, dyld's notifier %s, its header %s, uuid array %s (%lu)\n", who,
		list.version, list.infoArrayCount, list.infoArray ? "set" : "0", list.notification ? "set" : "0",
		list.dyldImageLoadAddress ? "set" : "0", list.uuidArray ? "set" : "0", (unsigned long) list.uuidArrayCount);
	if (list.version >= 15)
		printf("%s: shared cache %s, compact info %s (%llu bytes)\n", who, list.sharedCacheBaseAddress ? "set" : "0",
			list.compact_dyld_image_info_addr ? "set" : "0", (unsigned long long) list.compact_dyld_image_info_size);
	return list.version >= 15 && list.infoArrayCount > 0 && list.infoArrayCount < 100000 && list.notification != NULL;
}

int main(int argc, char** argv)
{
	if (argc > 1)
	{
		sleep(5);
		return 0;
	}
	setvbuf(stdout, NULL, _IONBF, 0);
	int ok = show("self", mach_task_self());
	pid_t child = fork();
	if (child == 0)
	{
		execl(argv[0], argv[0], "wait", (char*) NULL);
		_exit(127);
	}
	sleep(1);
	task_t task;
	kern_return_t kr = task_for_pid(mach_task_self(), child, &task);
	if (kr != KERN_SUCCESS)
	{
		printf("child: task_for_pid %d\n", kr);
		ok = 0;
	}
	else
		ok &= show("child", task);
	kill(child, SIGKILL);
	printf("TASK_DYLD_INFO names dyld's image list (this process and its child): %s\n", ok ? "right" : "WRONG");
	return !ok;
}
