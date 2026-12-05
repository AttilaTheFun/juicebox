// What DiskArbitration says of each disk: the keys of its description that decide whether it is mounted or asked about.
//   clang -fobjc-arc -framework Foundation -framework DiskArbitration -o disks list.m && ./disks disk0 disk3s1 disk3s5
// In the container (2026-12-05) every volume has its path but VolumeMountable=0 and no VolumeKind; on a Mac the
// APFS volumes are VolumeMountable=1, VolumeKind=apfs. (`diskutil list` hangs in the container: use this.)
#import <Foundation/Foundation.h>
#import <DiskArbitration/DiskArbitration.h>
int main(int argc, char** argv)
{
	@autoreleasepool
	{
		DASessionRef session = DASessionCreate(kCFAllocatorDefault);
		for (int i = 1; i < argc; i++)
		{
			DADiskRef disk = DADiskCreateFromBSDName(kCFAllocatorDefault, session, argv[i]);
			NSDictionary* d = disk ? CFBridgingRelease(DADiskCopyDescription(disk)) : nil;
			printf("%s:", argv[i]);
			for (NSString* key in @[ @"DAMediaWhole", @"DAMediaLeaf", @"DAMediaContent", @"DAVolumeMountable", @"DAVolumeKind", @"DAVolumePath", @"DAVolumeName", @"DAVolumeNetwork", @"DAMediaRemovable", @"DADeviceInternal", @"DAVolumeType" ])
				if (d[key]) printf(" %s=%s", [key substringFromIndex: 2].UTF8String, [[d[key] description] stringByReplacingOccurrencesOfString: @"\n" withString: @" "].UTF8String);
			printf("%s\n", d ? "" : " no description");
		}
	}
	return 0;
}
