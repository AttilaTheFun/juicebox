// The processor's sysctls, as a Mac answers them: hw.cpufamily and hw.cpusubfamily, and the features (hw.optional.*)
// that Accelerate, the ML runtimes and others choose their code by. Each is answered (exit status 0 only if all
// are), and every feature this prints as 1 the processor really has: compare with the Linux side's
// `grep -m1 Features /proc/cpuinfo` (applehost takes them from the process's HWCAPs). On a Mac VM, the same
// program prints that Mac's answers.
// xcrun clang -O1 -o hw-optional hw-optional.c && ./hw-optional
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>

static const char* const names[] = {
	"hw.cpufamily", "hw.cpusubfamily", "hw.optional.arm64", "hw.optional.floatingpoint", "hw.optional.AdvSIMD",
	"hw.optional.neon", "hw.optional.neon_hpfp", "hw.optional.neon_fp16", "hw.optional.armv8_crc32",
	"hw.optional.armv8_1_atomics", "hw.optional.armv8_2_fhm", "hw.optional.armv8_2_sha512", "hw.optional.armv8_2_sha3",
	"hw.optional.armv8_3_compnum", "hw.optional.ucnormal_mem", "hw.optional.arm.FEAT_FP16", "hw.optional.arm.FEAT_AES",
	"hw.optional.arm.FEAT_SHA256", "hw.optional.arm.FEAT_SHA512", "hw.optional.arm.FEAT_LSE",
	"hw.optional.arm.FEAT_DotProd", "hw.optional.arm.FEAT_FHM", "hw.optional.arm.FEAT_I8MM",
	"hw.optional.arm.FEAT_BF16", "hw.optional.arm.FEAT_PAuth", "hw.optional.arm.FEAT_BTI", "hw.optional.arm.FEAT_SME",
	"hw.optional.arm.FEAT_SME2", "hw.optional.arm.SME_F32F32", NULL,
};

int main(void)
{
	int failed = 0;
	for (int i = 0; names[i]; i++)
	{
		uint32_t value = 0;
		size_t length = sizeof(value);
		if (sysctlbyname(names[i], &value, &length, NULL, 0) != 0 || length != 4)
		{
			printf("%-34s NOT ANSWERED\n", names[i]);
			failed = 1;
			continue;
		}
		printf("%-34s %u\n", names[i], value);
	}
	return failed;
}
