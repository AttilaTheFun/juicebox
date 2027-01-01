// simulator-cache: a simulator's program has the simulator's shared cache and none of the Mac's. Started by simulator-cache.sh with
// `simctl spawn`; prints what it has where a Mac's own programs have the system's cache. The same lines as on a Mac (27.0.1).
#include <errno.h>
#include <mach/mach.h>
#include <mach-o/dyld_images.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

kern_return_t mach_vm_region_recurse(vm_map_t, mach_vm_address_t*, mach_vm_size_t*, natural_t*, vm_region_recurse_info_t, mach_msg_type_number_t*);
#define REGION_START 0x180000000ull

int main(void)
{
	uint64_t start = 0;
	int asked = syscall(294 /* shared_region_check_np */, &start);
	printf("the system's shared region: %s\n", asked ? strerror(errno) : "there");
	mach_vm_address_t at = REGION_START;
	mach_vm_size_t size = 0;
	natural_t depth = 999999;
	struct vm_region_submap_short_info_64 is;
	mach_msg_type_number_t count = VM_REGION_SUBMAP_SHORT_INFO_COUNT_64;
	kern_return_t kr = mach_vm_region_recurse(mach_task_self(), &at, &size, &depth, (vm_region_recurse_info_t) &is, &count);
	printf("the first memory there: %s, %s\n", kr ? mach_error_string(kr) : at == REGION_START ? "from its start" : "further on",
		kr || is.protection ? "some access" : "no access");
	struct task_dyld_info d;
	mach_msg_type_number_t n = TASK_DYLD_INFO_COUNT;
	task_info(mach_task_self(), TASK_DYLD_INFO, (task_info_t) &d, &n);
	const struct dyld_all_image_infos* all = (void*) d.all_image_info_addr;
	printf("its own cache: %s\n", all->sharedCacheBaseAddress > REGION_START ? "above the start" : all->sharedCacheBaseAddress ? "at the start" : "none");
	return 0;
}
