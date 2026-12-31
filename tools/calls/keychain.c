// keychain.c: the keychain that takes its rights from a program's signature (kSecUseDataProtectionKeychain): one item is stored, read,
// changed and removed, in the program's own group or in the one named. Each answer is a line: what, the status.
//   keychain <service> [-g <access group>] [-a <accessible>] add|read|update|delete|groups ...
#include <Security/Security.h>
#include <stdio.h>
#include <string.h>

static CFStringRef text(const char* s) { return CFStringCreateWithCString(NULL, s, kCFStringEncodingUTF8); }

int main(int argc, char** argv)
{
	CFMutableDictionaryRef item = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
	CFStringRef accessible = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
	if (argc < 3)
		return 2;
	CFDictionarySetValue(item, kSecClass, kSecClassGenericPassword);
	CFDictionarySetValue(item, kSecUseDataProtectionKeychain, kCFBooleanTrue);
	CFDictionarySetValue(item, kSecAttrService, text(argv[1]));
	CFDictionarySetValue(item, kSecAttrAccount, CFSTR("test"));
	for (int i = 2; i < argc; i++)
	{
		const char* what = argv[i];
		OSStatus status = 0;
		char more[128] = "";
		if (!strcmp(what, "-g") && i + 1 < argc)
		{
			CFDictionarySetValue(item, kSecAttrAccessGroup, text(argv[++i]));
			continue;
		}
		if (!strcmp(what, "-a") && i + 1 < argc)
		{
			const char* a = argv[++i];
			accessible = !strcmp(a, "unlocked") ? kSecAttrAccessibleWhenUnlocked : !strcmp(a, "unlocked-here") ? kSecAttrAccessibleWhenUnlockedThisDeviceOnly
				: !strcmp(a, "first") ? kSecAttrAccessibleAfterFirstUnlock : !strcmp(a, "passcode") ? kSecAttrAccessibleWhenPasscodeSetThisDeviceOnly : kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
			continue;
		}
		if (!strcmp(what, "add") || !strcmp(what, "update"))
		{
			const char* value = *what == 'a' ? "first" : "second";
			CFDataRef data = CFDataCreate(NULL, (const UInt8*) value, strlen(value));
			if (*what == 'a')
			{
				CFMutableDictionaryRef all = CFDictionaryCreateMutableCopy(NULL, 0, item);
				CFDictionarySetValue(all, kSecValueData, data);
				CFDictionarySetValue(all, kSecAttrAccessible, accessible);
				status = SecItemAdd(all, NULL);
			}
			else
			{
				const void* key = kSecValueData, *to = data;
				status = SecItemUpdate(item, CFDictionaryCreate(NULL, &key, &to, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks));
			}
		}
		else if (!strcmp(what, "read"))
		{
			CFMutableDictionaryRef one = CFDictionaryCreateMutableCopy(NULL, 0, item);
			CFTypeRef found = NULL;
			CFDictionarySetValue(one, kSecReturnData, kCFBooleanTrue);
			status = SecItemCopyMatching(one, &found);
			if (!status && found && CFGetTypeID(found) == CFDataGetTypeID())
				snprintf(more, sizeof(more), " \"%.*s\"", (int) CFDataGetLength(found), CFDataGetBytePtr(found));
		}
		else if (!strcmp(what, "delete"))
			status = SecItemDelete(item);
		else
			return 2;
		printf("%s: %d%s\n", what, (int) status, more);
	}
	return 0;
}
