// code-signatures.h on Linux: the pages of files given to it, and a profile against entitlements (no key and no real profile is
// needed: the certificate in the made ones is only bytes). usage: test [Mach-O file...]
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define CC_SHA1 test_sha1
#define CC_SHA256 test_sha256
unsigned char* test_sha1(const void*, uint32_t, unsigned char*);
unsigned char* test_sha256(const void*, uint32_t, unsigned char*);
#include "../../code-signatures.h"

static int failures;
#define CHECK(cond, ...) do { int ok_ = (cond) ? 1 : 0; printf("%s ", ok_ ? "ok   " : "WRONG"); printf(__VA_ARGS__); puts(""); failures += !ok_; } while (0)

static uint8_t* blob(uint32_t magic, const void* what, size_t length)
{
	uint8_t* b = malloc(length + 8);
	uint32_t words[2] = { __builtin_bswap32(magic), __builtin_bswap32((uint32_t) length + 8) };
	memcpy(b, words, 8);
	memcpy(b + 8, what, length);
	return b;
}

static uint8_t certificate[600];
static char base64[900];

static char* room_for(const struct signed_file* is) { return malloc(SIGNED_ROOM(is) + !SIGNED_ROOM(is)); }

// 1: refused; `said` has what and why. der: the second form too, if it isn't NULL
static char said[300];
static int judge_forms(const char* signer, const char* entitlements, const uint8_t* der, size_t der_length, const char* profile, const char* now)
{
	char list[4000];
	int n = snprintf(list, sizeof(list), "<?xml version=\"1.0\"?><!DOCTYPE plist><!-- <key>x</key> --><plist version=\"1.0\"><dict>%s</dict></plist>", entitlements ? entitlements : "");
	uint8_t cms[2000] = { 0x30, 0x82 };
	int at = 2 + sprintf((char*) cms + 2, "Apple Root CA%s", signer ? signer : "");
	memcpy(cms + at, certificate, sizeof(certificate));
	struct signed_file is = { .present = true, .entitlements = entitlements ? blob(0xfade7171u, list, n) : NULL, .second_entitlements = der ? blob(0xfade7172u, der, der_length) : NULL, .signature = signer ? blob(0xfade0b01u, cms, at + sizeof(certificate)) : NULL };
	struct signed_text refused, given = { profile, profile ? profile + strlen(profile) : NULL };
	const char* why = "";
	int r = signed_entitlement_refused(&is, given, now, room_for(&is), &refused, &why);
	snprintf(said, sizeof(said), "%.*s: %s", r ? (int) (refused.to - refused.from) : 0, r ? refused.from : "", why);
	return r;
}

static int judge(const char* signer, const char* entitlements, const char* profile, const char* now) { return judge_forms(signer, entitlements, NULL, 0, profile, now); }

// ---- entitlements in DER, written here
struct der { uint8_t bytes[3000]; size_t length; };
static struct der der(uint8_t tag, const void* what, size_t length)
{
	struct der d = { { tag }, 1 };
	if (length < 128)
		d.bytes[d.length++] = (uint8_t) length;
	else
		d.bytes[d.length++] = 0x82, d.bytes[d.length++] = (uint8_t) (length >> 8), d.bytes[d.length++] = (uint8_t) length;
	memcpy(d.bytes + d.length, what, length);
	d.length += length;
	return d;
}
static struct der der_text(const char* text) { return der(0x0c, text, strlen(text)); }
static struct der der_two(uint8_t tag, struct der a, struct der b)
{
	memcpy(a.bytes + a.length, b.bytes, b.length);
	return der(tag, a.bytes, a.length + b.length);
}
static struct der der_whole(struct der pairs) { return der_two(0x70, der(0x02, "\1", 1), der(0xb0, pairs.bytes, pairs.length)); }
static struct der der_one(const char* key, struct der value) { return der_whole(der_two(0x30, der_text(key), value)); }

static char* profile(const char* certificate, const char* expires, const char* devices, const char* entitlements)
{
	char* text = malloc(6000);
	sprintf(text, "0\x82 junk < more<junk><?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>DeveloperCertificates</key><array><data>%s</data></array>"
		"<key>Entitlements</key><dict>%s</dict><key>ExpirationDate</key><date>%s</date>%s<key>Name</key><string>a &lt;b&gt;</string></dict></plist> junk", certificate, entitlements, expires, devices);
	return text;
}

// ---- a signed file, made here, and damaged ones

enum { made_page = 4096, made_limit = 2 * made_page + 500, made_hashes = 44 + 20 + 7 * 32, made_directory = made_hashes + 3 * 32, made_size = made_limit + 5000 };
static uint32_t made_list, made_list_size, made_second, made_cms, made_end; // where its parts are

static void put_big(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static void put_little(uint8_t* p, uint32_t v) { memcpy(p, &v, 4); }

static uint32_t put_blob(uint8_t* p, uint32_t magic, const void* what, uint32_t length)
{
	put_big(p, magic);
	put_big(p + 4, length + 8);
	memcpy(p + 8, what, length);
	return length + 8;
}

static uint32_t make_signed(uint8_t* f, const char* list)
{
	memset(f, 0, made_size);
	put_little(f, 0xfeedfacf);
	put_little(f + 16, 2);
	put_little(f + 20, 40);
	put_little(f + 32, 0x19), put_little(f + 36, 24);
	put_little(f + 56, 0x1d), put_little(f + 60, 16);
	for (uint32_t i = 100; i < made_limit; i++)
		f[i] = (uint8_t) (i * 7 + i / 251);
	uint8_t* super = f + made_limit;
	uint8_t* directory = super + 12 + 4 * 8;
	uint32_t at = 12 + 4 * 8 + made_directory;
	made_list = made_limit + at, made_list_size = put_blob(super + at, 0xfade7171, list, (uint32_t) strlen(list));
	test_sha256(super + at, made_list_size, directory + made_hashes - 5 * 32);
	at += made_list_size;
	made_second = made_limit + at;
	uint32_t length = put_blob(super + at, 0xfade7172, "\x70\x05\x02\x01\x01\xb0\x00", 7);
	test_sha256(super + at, length, directory + made_hashes - 7 * 32);
	at += length;
	made_cms = made_limit + at;
	at += put_blob(super + at, 0xfade0b01, "Apple Root CA, Developer ID Application: Somebody", 49);
	put_big(super, 0xfade0cc0), put_big(super + 4, at), put_big(super + 8, 4);
	const uint32_t index[] = { 0, 12 + 4 * 8, 5, made_list - made_limit, 7, made_second - made_limit, 0x10000, made_cms - made_limit };
	for (int i = 0; i < 8; i++)
		put_big(super + 12 + 4 * i, index[i]);
	put_big(directory, 0xfade0c02), put_big(directory + 4, made_directory), put_big(directory + 8, 0x20400), put_big(directory + 16, made_hashes), put_big(directory + 24, 7);
	put_big(directory + 28, 3), put_big(directory + 32, made_limit);
	directory[36] = 32, directory[37] = 2, directory[39] = 12;
	put_little(f + 64, made_limit), put_little(f + 68, at); // (its load command is in the first page: before the hashes)
	for (int i = 0; i < 3; i++)
		test_sha256(f + i * made_page, i < 2 ? made_page : 500, directory + made_hashes + i * 32);
	return made_end = made_limit + at;
}

// Read in memory that ends where the file does: with the address sanitizer, a byte past it ends the test. -1: not a file it reads,
// -2: no signature, else how many pages are changed; + 1000: it asks for something it may not have
static int read_made(const uint8_t* file, uint32_t size)
{
	uint8_t* exact = malloc(size ? size : 1);
	memcpy(exact, file, size);
	struct signed_file is;
	uint64_t bad[2];
	int answer = !signed_file_read(exact, size, true, bad, 2, &is) ? -1 : !is.present ? -2 : (int) is.bad_count;
	struct signed_text refused, profile = { NULL, NULL };
	const char* why;
	if (answer >= 0 && is.team)
		answer += strlen(is.team) > size;
	if (answer >= 0 && signed_entitlement_refused(&is, profile, "2026-12-30T21:00:00Z", room_for(&is), &refused, &why))
		answer += 1000;
	free(exact);
	return answer;
}

static uint32_t next_random(void) { static uint64_t state = 20261231; state = state * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t) (state >> 33); }

static void damaged(void)
{
	static uint8_t good[made_size], f[made_size];
	static const char free_one[] = "<plist><dict><key>com.apple.security.x</key><true/></dict></plist>";
	uint32_t size = make_signed(good, free_one), directory = made_limit + 12 + 4 * 8;
	CHECK(read_made(good, size) == 0, "a file made here, as signed");
	bool all = true;
	for (uint32_t cut = 0; cut < size; cut += cut < 200 || cut >= made_limit ? 1 : 97)
		all = all && read_made(good, cut) < 0;
	CHECK(all, "cut short, at each length: no signature");
#define WITH(...) (memcpy(f, good, size), __VA_ARGS__, read_made(f, size))
	CHECK(WITH(f[made_page + 7] ^= 1) == 1 && WITH(f[200] ^= 1, f[made_limit - 1] ^= 1) == 2, "one changed byte, and two");
	CHECK(WITH(f[made_list + 20] ^= 1) == -2 && WITH(f[made_second + 9] ^= 1) == -2, "a changed byte in what it asks for, in either form");
	CHECK(WITH(put_big(f + made_limit + 12 + 8, 99)) == -2 && WITH(put_big(f + made_limit + 12 + 16, 99)) == -2, "what it asks for isn't there, and the directory has its hash");
	CHECK(WITH(put_big(f + directory + 24, 4)) == -2, "it asks for something, and the directory has no hash of it");
	static const uint32_t wild[] = { 0, 1, 3, 4, 7, 8, 11, 12, 43, 44, 0x7fffffff, 0x80000000, 0xfffffff0, 0xfffffff7, 0xfffffff8, 0xfffffffc, 0xffffffff };
	int before = failures;
	uint32_t places = 0;
	for (uint32_t w = 0; w < sizeof(wild) / sizeof(wild[0]); w++)
		for (uint32_t at = 0; at < size; at += 4)
		{
			if (at == 80)
				at = made_limit; // (what is before are the pages)
			bool little = at < made_limit;
			if (WITH(little ? put_little(f + at, wild[w]) : put_big(f + at, wild[w])) == 0 && at >= made_list && at + 4 <= made_cms)
				failures++;
			places++;
		}
	CHECK(failures == before, "%u times a wild number, in each place of its header and signature", places);
	static const char* const lists[] = { "", "<", ">", "<>", "</>", "<dict", "<dict>", "<dict/>", "</dict>", "<!--", "<!---->", "<!-- <dict> --", "<?", "<plist>", "no tag", "<dict><key>", "<dict><key>a",
		"<dict><key>a</key>", "<dict><key>a</key><", "<dict><key/><true/></dict>", "<dict><key>a</key><array><string></array></dict>", "<dict><dict><dict>" };
	for (uint32_t i = 0; i < sizeof(lists) / sizeof(lists[0]); i++)
		size = make_signed(f, lists[i]), all = all && read_made(f, size) >= 0;
	CHECK(all, "lists without a tag, and cut ones: read to their end");
	size = make_signed(good, "<plist><dict><key>dev.x</key><true/></dict></plist>");
	CHECK(read_made(good, size) == 1000, "a file made here that asks for too much");
	uint32_t runs = 20000, passed = 0;
	for (uint32_t i = 0; i < runs; i++)
	{
		memcpy(f, good, size);
		bool signed_part = false; // (pages, or what it asks for: a change there never passes)
		for (uint32_t k = 1 + next_random() % 6; k; k--)
		{
			uint32_t at = next_random() % 3 ? made_limit + next_random() % (size - made_limit) : next_random() % 100;
			uint8_t was = f[at];
			f[at] = next_random() % 2 ? (uint8_t) next_random() : (uint8_t) (was ^ (1u << next_random() % 8));
			signed_part = signed_part || (f[at] != good[at] && (at < made_limit || (at >= made_list && at < made_cms)));
		}
		int answer = read_made(f, i % 16 ? size : next_random() % size);
		passed += signed_part && answer == 0;
	}
	CHECK(passed == 0, "%u files with random bytes in the header and the signature: %u that a change got through", runs, passed);
	char* text = profile(base64, "2044-01-01T00:00:00Z", "<key>ProvisionsAllDevices</key><true/>", "<key>dev.*</key><string>a</string><key>dev.x</key><array><string>*</string></array>");
	size_t length = strlen(text);
	for (uint32_t i = 0; i < runs / 4; i++)
	{
		size_t use = i % 4 ? length : next_random() % length;
		char* exact = malloc(use + 1);
		memcpy(exact, text, use);
		exact[use] = 0;
		for (uint32_t k = next_random() % 8; k && use; k--)
			exact[next_random() % use] = "<>/! -kd"[next_random() % 8];
		judge("Developer ID Application: Somebody", "<key>dev.x</key><array><string>a</string></array>", exact, "2026-12-30T21:00:00Z");
		free(exact);
	}
	CHECK(true, "%u damaged profiles, read to their end", runs / 4);
}

int main(int n, char** a)
{
	for (int i = 0; i < (int) sizeof(certificate); i++)
		certificate[i] = (uint8_t) (i * 37 + i / 7);
	static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char* out = base64;
	for (int i = 0; i < (int) sizeof(certificate); i += 3)
	{
		uint32_t v = certificate[i] << 16 | certificate[i + 1] << 8 | certificate[i + 2];
		for (int k = 18; k >= 0; k -= 6)
			*out++ = digits[v >> k & 63];
		if (i % 48 == 45)
			*out++ = '\n';
	}
	unsigned char hash[32], other[32];
	(void) other;
	test_sha256("abc", 3, hash);
	CHECK(hash[0] == 0xba && hash[1] == 0x78 && hash[31] == 0xad, "SHA-256");
	char now[32], theirs[32];
	bool same = true;
	for (int64_t t = 0; t < 8000000000ll; t += 1234577)
	{
		time_t seconds = t;
		signed_time(t, now);
		strftime(theirs, sizeof(theirs), "%Y-%m-%dT%H:%M:%SZ", gmtime(&seconds));
		same = same && strcmp(now, theirs) == 0;
	}
	CHECK(same, "times, 1970 to 2223, as the C library writes them");

	static const char id[] = "Developer ID Application: Somebody", today[] = "2026-12-30T21:00:00Z", later[] = "2044-01-01T00:00:00Z";
	static const char groups[] = "<key>com.apple.security.app-sandbox</key><true/><key>keychain-access-groups</key><array><string>TEAM.one</string></array>";
	const char* all = "<key>ProvisionsAllDevices</key><true/>";
	const char* allows = "<key>keychain-access-groups</key><array><string>TEAM.*</string></array><key>com.apple.developer.aps-environment</key><string>production</string>"
		"<key>com.apple.developer.networking.networkextension</key><array><string>dns-proxy-systemextension</string><string>packet-tunnel-provider-systemextension</string></array>"
		"<key>com.apple.vm.networking</key><false/><key>com.apple.developer.icloud-services</key><string>*</string>";
	CHECK(!judge(NULL, "", NULL, today), "ad hoc, nothing asked for");
	CHECK(!judge(NULL, "<key>com.apple.security.get-task-allow</key><true/><key>com.apple.application-identifier</key><string>x</string>", NULL, today), "ad hoc, free ones");
	CHECK(judge(NULL, "<key>get-task-allow</key><true/>", NULL, today), "ad hoc, get-task-allow without its prefix");
	CHECK(judge(NULL, "<key>com.apple.developer.team-identifier</key><string>x</string>", NULL, today), "ad hoc, a team's identifier");
	CHECK(judge(NULL, groups, NULL, today), "ad hoc, keychain groups refused (%s)", said);
	CHECK(judge(NULL, groups, profile(base64, later, all, allows), today), "ad hoc with a profile, refused (%s)", said);
	CHECK(judge(NULL, "<key>dev.nothing</key><false/>", NULL, today), "ad hoc, an unknown one, false, refused (%s)", said);
	CHECK(!judge(id, "<key>com.apple.security.app-sandbox</key><true/>", NULL, today), "signed, a free one, no profile");
	CHECK(judge(id, groups, NULL, today), "signed, no profile, refused (%s)", said);
	CHECK(!judge(id, groups, profile(base64, later, all, allows), today), "signed, covered");
	CHECK(judge(id, groups, profile(base64, "2026-12-30T20:59:59Z", all, allows), today), "expired, refused (%s)", said);
	CHECK(judge(id, groups, profile("AAAA", later, all, allows), today), "another certificate's, refused (%s)", said);
	CHECK(judge(id, groups, profile(base64, later, "<key>ProvisionedDevices</key><array><string>1</string></array>", allows), today), "for named devices, refused (%s)", said);
	CHECK(judge(id, groups, "not a profile", today), "no property list in it, refused (%s)", said);
	CHECK(judge(id, "<key>keychain-access-groups</key><array><string>TEAM.one</string><string>OTHER.two</string></array>", profile(base64, later, all, allows), today),
		"one group of two isn't covered, refused (%s)", said);
	CHECK(judge(id, "<key>keychain-access-groups</key><array><string>TEAM</string></array>", profile(base64, later, all, allows), today), "a shorter name, refused");
	CHECK(!judge(id, "<key>com.apple.developer.aps-environment</key><string>production</string>", profile(base64, later, all, allows), today), "a string, covered");
	CHECK(judge(id, "<key>com.apple.developer.aps-environment</key><string>development</string>", profile(base64, later, all, allows), today), "another string, refused");
	CHECK(!judge(id, "<key>com.apple.developer.networking.networkextension</key><array><string>packet-tunnel-provider-systemextension</string></array>",
		profile(base64, later, all, allows), today), "one of a list, covered");
	CHECK(!judge(id, "<key>com.apple.developer.icloud-services</key><array><string>CloudKit</string></array>", profile(base64, later, all, allows), today), "a list, \"*\" allows");
	CHECK(judge(id, "<key>com.apple.vm.networking</key><true/>", profile(base64, later, all, allows), today), "true where the profile says false, refused");
	CHECK(judge(id, "<key>com.apple.vm.hypervisor</key><true/>", profile(base64, later, all, allows), today), "not in the profile, refused (%s)", said);
	CHECK(!judge("Software Signing", "<key>com.apple.private.tcc.manager</key><true/>", NULL, today), "Apple's own needs none");

	// a dictionary in one: every character of its keys and texts counts, the white space between them doesn't
	static const struct { const char *wanted, *allowed; bool same; } nested_ones[] = {
		{ "<key>k</key><string>ab</string>", "<key>k</key><string>ab</string>", true },
		{ "<key>k</key><string>ab</string>", "\n\t\t<key>k</key>\n\t\t<string>ab</string>\n\t", true },
		{ "<key>k</key><array><string>a</string><integer>1</integer></array>", "<key>k</key> <array>\n<string>a</string>\n<integer>1</integer>\n</array>", true },
		{ "<key>k</key><dict/>", "<key>k</key><dict></dict>", true },
		{ "<key>k</key><string>a b</string>", "<key>k</key><string>ab</string>", false },
		{ "<key>a b</key><string>x</string>", "<key>ab</key><string>x</string>", false },
		{ "<key>k</key><string> a</string>", "<key>k</key><string>a</string>", false },
		{ "<key>k</key><string> </string>", "<key>k</key><string></string>", false },
		{ "<key>k</key><string> </string>", "<key>k</key><string/>", false },
		{ "<key>k</key><string>a</string>", "<key>k</key><integer>a</integer>", false },
		{ "<key>k</key><true/>", "<key>k</key><false/>", false },
		{ "<key>k</key><string>a</string><key>l</key><true/>", "<key>k</key><string>a</string>", false },
		{ "<key>k</key><string>a</string>", "<key>k</key><string>a</string><key>l</key><true/>", false },
		{ "<key>k</key><array><string>a</string><string>b</string></array>", "<key>k</key><array><string>b</string><string>a</string></array>", false },
		{ "<key>k</key><array><string>a</string></array>", "<key>k</key><array><string>a</string><string>b</array>", false },
	};
	for (unsigned i = 0; i < sizeof(nested_ones) / sizeof(nested_ones[0]); i++)
	{
		char asks[400], covers[400];
		snprintf(asks, sizeof(asks), "<key>com.apple.developer.x</key><dict>%s</dict>", nested_ones[i].wanted);
		snprintf(covers, sizeof(covers), "<key>com.apple.developer.x</key><dict>%s</dict>", nested_ones[i].allowed);
		CHECK(judge(id, asks, profile(base64, later, all, covers), today) == !nested_ones[i].same, "a dictionary, %s: %s", nested_ones[i].same ? "covered" : "refused", nested_ones[i].wanted);
	}

	// the second form
	struct der yes = der(0x01, "\xff", 1), no = der(0x01, "", 1), free_one = der_one("com.apple.security.cs.allow-jit", yes);
	struct der group = der_one("keychain-access-groups", der(0x30, der_text("TEAM.one").bytes, der_text("TEAM.one").length));
#define FORMS(signer, list, d, profile) judge_forms(signer, list, (d).bytes, (d).length, profile, today)
	const char* jit = "<key>com.apple.security.cs.allow-jit</key><true/>";
	CHECK(!FORMS(NULL, NULL, free_one, NULL), "DER alone, a free one");
	CHECK(FORMS(NULL, NULL, group, NULL), "DER alone, keychain groups refused (%s)", said);
	CHECK(FORMS(NULL, jit, group, NULL), "a free one in the list, keychain groups in DER, refused (%s)", said);
	CHECK(FORMS(NULL, groups, free_one, NULL), "the other way round, refused (%s)", said);
	CHECK(!FORMS(id, NULL, group, profile(base64, later, all, allows)), "DER alone, signed, covered");
	CHECK(FORMS(id, NULL, group, NULL), "DER alone, signed, no profile, refused (%s)", said);
	CHECK(FORMS(id, NULL, der_one("com.apple.vm.networking", yes), profile(base64, later, all, allows)), "true in DER where the profile says false, refused");
	CHECK(!FORMS(id, NULL, der_one("com.apple.vm.networking", no), profile(base64, later, all, allows)), "false in DER where the profile says false");
	CHECK(FORMS(id, NULL, der_one("com.apple.developer.aps-environment", der_text("development")), profile(base64, later, all, allows)), "another string in DER, refused");
	struct der older = der_two(0x30, der_text("keychain-access-groups"), der(0x01, "\xff", 1));
	older = der(0x31, older.bytes, older.length);
	CHECK(FORMS(NULL, NULL, older, NULL), "the older form of DER, refused (%s)", said);
	CHECK(!FORMS(NULL, NULL, der_whole((struct der) { .length = 0 }), NULL), "DER, nothing asked for");
	CHECK(!FORMS("Software Signing", NULL, group, NULL), "DER, Apple's own needs none");
	char text[3000];
	struct der inner = der_two(0xb0, der_two(0x30, der_text("a&b"), der_two(0x30, der(0x02, "\xfe\xd4", 2), der_text("<x>"))), der_two(0x30, der_text("n"), der(0xb0, "", 0)));
	struct der nested = der_one("dev.x", inner);
	uint8_t* nested_blob = blob(0xfade7172u, nested.bytes, nested.length);
	struct signed_text as = signed_list_of_der(nested_blob, text, sizeof(text));
	const char* means = "<dict><key>dev.x</key><dict><key>a&amp;b</key><array><integer>-300</integer><string>&lt;x&gt;</string></array><key>n</key><dict/></dict></dict>";
	CHECK(as.from && as.to - as.from == (long) strlen(means) && memcmp(as.from, means, strlen(means)) == 0, "a dictionary in one, with a list, a number and a text, as a property list");
	for (size_t room = 0; room < strlen(means); room++)
	{
		char* small = malloc(room + 1); // (the sanitizer says if more is written)
		if (signed_list_of_der(nested_blob, small, room).from)
			CHECK(false, "with room for %zu", room);
		free(small);
	}
	int cut = 0, changed = 0;
	for (size_t length = 0; length < nested.length; length++)
	{
		uint8_t* b = blob(0xfade7172u, nested.bytes, length);
		cut += signed_list_of_der(b, text, sizeof(text)).from != NULL;
		free(b);
	}
	CHECK(cut == 0, "cut off anywhere it isn't read");
	for (size_t at = 0; at < nested.length; at++)
		for (int v = 0; v < 256; v++)
		{
			uint8_t* b = blob(0xfade7172u, nested.bytes, nested.length);
			b[8 + at] = (uint8_t) v;
			struct signed_file is = { .second_entitlements = b };
			char* to = room_for(&is);
			struct signed_text l = signed_list_of_der(b, to, SIGNED_ROOM(&is));
			changed += l.from != NULL;
			free(to);
			free(b);
		}
	CHECK(changed > (int) nested.length, "any byte changed: read or not (%d of %d), within its bounds", changed, (int) nested.length * 256);
	struct der deep = der(0x30, "", 0);
	for (int i = 0; i < 40; i++)
		deep = der(0x30, deep.bytes, deep.length);
	CHECK(FORMS(NULL, NULL, der_one("com.apple.security.x", deep), NULL), "lists 40 deep aren't read, refused (%s)", said);

	damaged();

	for (int i = 1; i < n; i++)
	{
		int fd = open(a[i], O_RDONLY);
		struct stat s;
		if (fd < 0 || fstat(fd, &s) || !s.st_size)
			continue;
		const uint8_t* f = mmap(0, s.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
		const uint8_t* at = f;
		uint64_t size = s.st_size;
		if (signed_big32(f) == 0xcafebabe)
			for (uint32_t k = 0; k < signed_big32(f + 4); k++)
				if (signed_big32(f + 8 + 20 * k) == 0x100000c)
					at = f + signed_big32(f + 16 + 20 * k), size = signed_big32(f + 20 + 20 * k);
		struct signed_file is;
		uint64_t bad[3];
		clock_t from = clock();
		bool read = signed_file_read(at, size, true, bad, 3, &is);
		printf("%s: %s, %s, flags %x, pages of %u, %u changed; %s%s; %.0f MB/s\n", a[i], read ? "read" : "not read", is.present ? "signed" : "NO SIGNATURE", is.flags, is.page_size,
			is.bad_count, is.signature ? "certificate" : "ad hoc", is.team ? ", a team" : "", size / 1e6 / ((double) (clock() - from + 1) / CLOCKS_PER_SEC));
		// (the two forms say the same)
		struct signed_text one, two, list = { NULL, NULL };
		if (is.entitlements && is.second_entitlements)
		{
			list = (struct signed_text) { (const char*) is.entitlements + 8, (const char*) is.entitlements + signed_big32(is.entitlements + 4) };
			struct signed_text second = signed_list_of_der(is.second_entitlements, room_for(&is), SIGNED_ROOM(&is));
			int same = 0, others = 0;
			struct signed_tag tag, tag_two;
			struct signed_text key, value, value_two;
			if (second.from && signed_dictionary(list, &one) && signed_dictionary(second, &two))
			{
				for (const char* p = one.from; signed_next_pair(&p, one.to, &key, &tag, &value); )
					if (signed_look_up(two, key, &tag_two, &value_two) && signed_same(&tag, value, &tag_two, value_two, 0))
						same++;
					else
						others++, printf("    only in the list: %.*s\n", (int) (key.to - key.from), key.from);
				for (const char* p = two.from; signed_next_pair(&p, two.to, &key, &tag, &value); )
					same--;
			}
			printf("    %s\n", !second.from ? "DER NOT READ" : same || others ? "THE FORMS DIFFER" : "both forms say the same");
		}
		// (an app's program: with its profile)
		char path[4096];
		snprintf(path, sizeof(path), "%s", a[i]);
		char* program = strstr(path, "/Contents/MacOS/");
		if (program)
			strcpy(program + 10, "embedded.provisionprofile");
		int profile_fd = program ? open(path, O_RDONLY) : -1;
		const char* text = profile_fd >= 0 && fstat(profile_fd, &s) == 0 ? mmap(0, s.st_size, PROT_READ, MAP_PRIVATE, profile_fd, 0) : NULL;
		struct signed_text profile = { text, text ? text + s.st_size : NULL }, refused;
		const char* why = "";
		signed_time(time(NULL), now);
		if (signed_entitlement_refused(&is, profile, now, room_for(&is), &refused, &why))
			printf("    refused: %.*s, %s\n", (int) (refused.to - refused.from), refused.from, why);
		else
			printf("    its entitlements are allowed%s\n", is.entitlements || is.second_entitlements ? text ? ", with its profile" : ", without a profile" : ": it has none");
	}
	return failures ? 1 : 0;
}
