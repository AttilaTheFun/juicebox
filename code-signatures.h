// What a Mach-O file's code signature says: which of its pages are the signed ones, and whether it may ask for the entitlements
// it has. As XNU and AMFI look at it when a program starts or a library is loaded, measured on macOS 27.0.1
// (tools/calls/signatures.mac.txt). Plain C over files in memory, so that it is tested on Linux too (tools/code-signatures/test.sh).
struct signed_file
{
	bool present; // it has a signature with a code directory
	uint32_t flags, page_size, bad_count;
	uint64_t limit; // how much of the file the signature covers
	const uint8_t* directory; // the one used, in the file; and the others below, NULL where there is none
	const uint8_t* entitlements; // the blob with the property list
	const uint8_t* second_entitlements; // the same in DER
	const uint8_t* signature; // the CMS blob; an ad hoc signature has none, or an empty one
	const char* team; // the team's name in the code directory: only a certificate's word for it counts (`signature`)
};

// (no address needs to be an aligned one: a damaged file's needn't be)
static uint32_t signed_little32(const uint8_t* p) { return (uint32_t) p[3] << 24 | (uint32_t) p[2] << 16 | (uint32_t) p[1] << 8 | p[0]; }
static uint32_t signed_big32(const uint8_t* p) { return (uint32_t) p[0] << 24 | (uint32_t) p[1] << 16 | (uint32_t) p[2] << 8 | p[3]; }

// (hash types 1 SHA-1, 2 SHA-256, 3 SHA-256 cut to 20 bytes; the best one is used, as XNU ranks them. 4, SHA-384, isn't known here)
static int signed_rank(uint8_t type) { return type == 2 ? 3 : type == 3 ? 2 : type == 1 ? 1 : 0; }

static void signed_hash(uint8_t type, const uint8_t* data, uint32_t length, uint8_t out[32])
{
	if (type == 1)
		CC_SHA1(data, length, out);
	else
		CC_SHA256(data, length, out);
}

// file: one architecture's part, of `size` bytes. False: not a Mach-O file this can read (nothing is said about it).
// check_pages: each page is hashed; bad_count is how many aren't the signed ones, and `bad` gets where they start (from the
// part's start), `room` of them at most.
static bool signed_file_read(const uint8_t* file, uint64_t size, bool check_pages, uint64_t* bad, uint32_t room, struct signed_file* is)
{
	memset(is, 0, sizeof(*is));
	if (size < 32 || signed_little32(file) != 0xfeedfacfu)
		return false;
	uint32_t count = signed_little32(file + 16), commands = signed_little32(file + 20);
	if ((uint64_t) commands + 32 > size)
		return false;
	uint64_t offset = 0, length = 0;
	for (uint64_t at = 32, i = 0; i < count && at + 16 <= 32 + (uint64_t) commands; i++)
	{
		uint32_t size_of = signed_little32(file + at + 4);
		if (signed_little32(file + at) == 0x1d /* LC_CODE_SIGNATURE */)
			offset = signed_little32(file + at + 8), length = signed_little32(file + at + 12);
		if (size_of < 8)
			return false;
		at += size_of;
	}
	if (!offset || length < 12 || offset + length > size || signed_big32(file + offset) != 0xfade0cc0u)
		return true;
	const uint8_t* super = file + offset;
	uint32_t blobs = signed_big32(super + 8);
	for (uint32_t i = 0; i < blobs && 12 + 8 * ((uint64_t) i + 1) <= length; i++)
	{
		uint32_t kind = signed_big32(super + 12 + 8 * i), at = signed_big32(super + 16 + 8 * i);
		if ((uint64_t) at + 8 > length || (uint64_t) at + signed_big32(super + at + 4) > length)
			continue;
		const uint8_t* blob = super + at;
		uint32_t magic = signed_big32(blob), size_of = signed_big32(blob + 4);
		if (size_of < 8)
			continue;
		if (magic == 0xfade0c02u && (kind == 0 || (kind >= 0x1000 && kind < 0x1005)) && size_of >= 44
			&& signed_rank(blob[37]) > (is->directory ? signed_rank(is->directory[37]) : 0))
			is->directory = blob;
		else if (magic == 0xfade7171u && kind == 5)
			is->entitlements = blob;
		else if (magic == 0xfade7172u && kind == 7)
			is->second_entitlements = blob;
		else if (magic == 0xfade0b01u && kind == 0x10000 && size_of > 8)
			is->signature = blob;
	}
	const uint8_t* directory = is->directory;
	if (!directory)
		return true;
	uint32_t whole = signed_big32(directory + 4), hashes = signed_big32(directory + 16), slots = signed_big32(directory + 28);
	uint32_t version = signed_big32(directory + 8);
	uint8_t each = directory[36], type = directory[37], shift = directory[39];
	is->limit = signed_big32(directory + 32);
	if (version >= 0x20300 && whole >= 64 && (signed_big32(directory + 56) || signed_big32(directory + 60)))
		is->limit = (uint64_t) signed_big32(directory + 56) << 32 | signed_big32(directory + 60);
	uint32_t most = type == 1 || type == 3 ? 20 : 32;
	if (each == 0 || each > most || (shift && (shift < 12 || shift > 14)) || (uint64_t) hashes + (uint64_t) slots * each > whole || is->limit > size)
		return true; // (no signature XNU would take)
	is->page_size = shift ? 1u << shift : 0;
	// (what the program asks for is signed by its hash, in front of the pages': 5 the list, 7 its second form)
	uint32_t special = signed_big32(directory + 24);
	for (uint32_t i = 0; i < 2; i++)
	{
		const uint8_t* blob = i ? is->second_entitlements : is->entitlements;
		uint32_t slot = i ? 7 : 5;
		const uint8_t* signed_as = special >= slot && hashes >= 44 + slot * each ? directory + hashes - slot * each : NULL;
		uint8_t hash[32] = { 0 };
		if (blob)
			signed_hash(type, blob, signed_big32(blob + 4), hash);
		if (blob ? !signed_as || memcmp(hash, signed_as, each) != 0 : signed_as && memcmp(hash, signed_as, each) != 0)
			return true; // (nor this one)
	}
	is->present = true;
	is->flags = signed_big32(directory + 12);
	uint32_t team = version >= 0x20200 && whole >= 52 ? signed_big32(directory + 48) : 0;
	if (team && team < whole && memchr(directory + team, 0, whole - team))
		is->team = (const char*) directory + team;
	if (!check_pages)
		return true;
	uint8_t hash[32];
	uint64_t page = shift ? 1ull << shift : is->limit;
	for (uint64_t slot = 0, at = 0; at < is->limit; slot++, at += page)
	{
		uint64_t end = at + page < is->limit ? at + page : is->limit;
		bool good = slot < slots && end - at <= 0xffffffffu;
		if (good)
		{
			signed_hash(type, file + at, (uint32_t) (end - at), hash);
			good = memcmp(hash, directory + hashes + slot * each, each) == 0;
		}
		if (!good && is->bad_count++ < room)
			bad[is->bad_count - 1] = at;
	}
	return true;
}

// ---- property lists (XML, as signatures and profiles hold them)

struct signed_text { const char* from; const char* to; };

struct signed_tag { const char* name; size_t length; bool closes, empty; const char* before; const char* after; };

static bool signed_next_tag(const char* p, const char* end, struct signed_tag* tag)
{
	while (p < end)
	{
		const char* open = memchr(p, '<', end - p);
		const char* close = open ? memchr(open, '>', end - open) : NULL;
		if (!close)
			return false;
		if (end - open > 4 && memcmp(open, "<!--", 4) == 0)
		{
			for (p = open + 4; p + 3 <= end && memcmp(p, "-->", 3) != 0; p++)
				;
			p += 3;
			continue;
		}
		if (open[1] == '?' || open[1] == '!')
		{
			p = close + 1;
			continue;
		}
		tag->before = open;
		tag->after = close + 1;
		tag->closes = open[1] == '/';
		tag->empty = close[-1] == '/';
		tag->name = open + 1 + tag->closes;
		const char* over = tag->name;
		while (over < close && *over != '/' && *over != ' ' && *over != '\t' && *over != '\n' && *over != '\r')
			over++;
		tag->length = over - tag->name;
		return true;
	}
	return false;
}

static bool signed_tag_is(const struct signed_tag* tag, const char* name)
{
	return tag->length == strlen(name) && memcmp(tag->name, name, tag->length) == 0;
}

// The next element from *p on: its opening tag, and what is between that and its closing one. *p: past it. False: no more.
static bool signed_next_element(const char** p, const char* end, struct signed_tag* tag, struct signed_text* inside)
{
	if (!signed_next_tag(*p, end, tag) || tag->closes)
		return false;
	inside->from = inside->to = tag->after;
	*p = tag->after;
	if (tag->empty)
		return true;
	int depth = 1;
	struct signed_tag next;
	while (signed_next_tag(*p, end, &next))
	{
		*p = next.after;
		if (next.length != tag->length || memcmp(next.name, tag->name, tag->length) != 0 || next.empty)
			continue;
		depth += next.closes ? -1 : 1;
		if (depth == 0)
		{
			inside->to = next.before;
			return true;
		}
	}
	return false;
}

// the dictionary of a property list
static bool signed_dictionary(struct signed_text list, struct signed_text* dictionary)
{
	const char* p = list.from;
	struct signed_tag tag;
	do
	{
		if (!signed_next_tag(p, list.to, &tag))
			return false;
		p = tag.after;
	} while (!signed_tag_is(&tag, "dict"));
	p = tag.before;
	return signed_next_element(&p, list.to, &tag, dictionary);
}

static bool signed_next_pair(const char** p, const char* end, struct signed_text* key, struct signed_tag* tag, struct signed_text* value)
{
	struct signed_tag key_tag;
	return signed_next_element(p, end, &key_tag, key) && signed_tag_is(&key_tag, "key") && signed_next_element(p, end, tag, value);
}

static bool signed_look_up(struct signed_text dictionary, struct signed_text name, struct signed_tag* tag, struct signed_text* value)
{
	const char* p = dictionary.from;
	struct signed_text key;
	while (signed_next_pair(&p, dictionary.to, &key, tag, value))
		if (key.to - key.from == name.to - name.from && memcmp(key.from, name.from, key.to - key.from) == 0)
			return true;
	return false;
}

static struct signed_text signed_name(const char* name) { return (struct signed_text) { name, name + strlen(name) }; }

static bool signed_true(struct signed_text dictionary, const char* name)
{
	struct signed_tag tag;
	struct signed_text value;
	return signed_look_up(dictionary, signed_name(name), &tag, &value) && signed_tag_is(&tag, "true");
}

// ---- entitlements

// Those that any signature may give (measured with ad hoc ones on macOS 27.0.1): the others need a provisioning profile, and a
// program without one is killed at its start.
static bool signed_entitlement_is_free(struct signed_text name)
{
	static const char* const free_ones[] = { "com.apple.security.", "com.apple.application-identifier" };
	for (unsigned i = 0; i < sizeof(free_ones) / sizeof(free_ones[0]); i++)
	{
		size_t has = strlen(free_ones[i]), length = name.to - name.from;
		if (length >= has && memcmp(name.from, free_ones[i], has) == 0 && (length == has || free_ones[i][has - 1] == '.'))
			return true;
	}
	return false;
}

// a profile's "ABC.*" allows whatever starts with "ABC."
static bool signed_string_allowed(struct signed_text wanted, struct signed_text allowed)
{
	size_t length = wanted.to - wanted.from, most = allowed.to - allowed.from;
	if (most && allowed.to[-1] == '*')
		return length >= most - 1 && memcmp(wanted.from, allowed.from, most - 1) == 0;
	return length == most && memcmp(wanted.from, allowed.from, most) == 0;
}

static bool signed_string_allowed_by(struct signed_text wanted, const struct signed_tag* tag, struct signed_text allowed)
{
	if (signed_tag_is(tag, "string"))
		return signed_string_allowed(wanted, allowed);
	const char* p = allowed.from;
	struct signed_tag each;
	struct signed_text one;
	while (signed_tag_is(tag, "array") && signed_next_element(&p, allowed.to, &each, &one))
		if (signed_tag_is(&each, "string") && signed_string_allowed(wanted, one))
			return true;
	return false;
}

// Do two elements hold the same? Dictionaries and lists element by element, in their order (each list has its own white space
// between them); everything else character by character.
static bool signed_same(const struct signed_tag* tag, struct signed_text a, const struct signed_tag* other, struct signed_text b, int depth)
{
	if (depth > 16 || tag->length != other->length || memcmp(tag->name, other->name, tag->length) != 0)
		return false;
	if (!signed_tag_is(tag, "dict") && !signed_tag_is(tag, "array"))
		return a.to - a.from == b.to - b.from && memcmp(a.from, b.from, a.to - a.from) == 0;
	for (;;)
	{
		struct signed_tag one, two;
		struct signed_text in_one, in_two;
		const char* p = a.from;
		const char* q = b.from;
		bool more = signed_next_element(&a.from, a.to, &one, &in_one);
		if (more != signed_next_element(&b.from, b.to, &two, &in_two))
			return false;
		if (!more) // (nothing is left, not even a damaged element)
			return !signed_next_tag(p, a.to, &one) && !signed_next_tag(q, b.to, &two);
		if (!signed_same(&one, in_one, &two, in_two, depth + 1))
			return false;
	}
}

static bool signed_value_allowed(const struct signed_tag* tag, struct signed_text wanted, const struct signed_tag* allowed_tag, struct signed_text allowed)
{
	if (signed_tag_is(tag, "false"))
		return true;
	if (signed_tag_is(tag, "true"))
		return signed_tag_is(allowed_tag, "true");
	if (signed_tag_is(tag, "string"))
		return signed_string_allowed_by(wanted, allowed_tag, allowed);
	if (signed_tag_is(tag, "array"))
	{
		const char* p = wanted.from;
		struct signed_tag each;
		struct signed_text one;
		while (signed_next_element(&p, wanted.to, &each, &one))
			if (!signed_tag_is(&each, "string") || !signed_string_allowed_by(one, allowed_tag, allowed))
				return false;
		return true;
	}
	return signed_same(tag, wanted, allowed_tag, allowed, 0);
}

static bool signed_contains(const uint8_t* in, size_t length, const void* what, size_t size)
{
	const uint8_t* p = in;
	const uint8_t* end = in + length;
	while (size && p && p + size <= end && (p = memchr(p, *(const uint8_t*) what, end - p - size + 1)))
		if (memcmp(p++, what, size) == 0)
			return true;
	return false;
}

// Does `signature` hold the certificate that a profile gives in base 64? (compared as it is read, from each place it may start at)
static bool signed_by_certificate(const uint8_t* signature, size_t length, struct signed_text text)
{
	uint8_t start[256];
	size_t have = 0;
	uint32_t bits = 0;
	int count = 0;
	for (const char* p = text.from; p < text.to && have < sizeof(start); p++)
	{
		int v = *p >= 'A' && *p <= 'Z' ? *p - 'A' : *p >= 'a' && *p <= 'z' ? *p - 'a' + 26 : *p >= '0' && *p <= '9' ? *p - '0' + 52 : *p == '+' ? 62 : *p == '/' ? 63 : -1;
		if (v < 0)
			continue;
		bits = bits << 6 | v;
		if (++count % 4 != 1) // (four digits are three bytes: the first of them has none whole)
			start[have++] = (uint8_t) (bits >> (count % 4 == 2 ? 4 : count % 4 == 3 ? 2 : 0));
	}
	// (a certificate's first 256 bytes hold its serial number and its issuer)
	return have == sizeof(start) && signed_contains(signature, length, start, have);
}

// A time (seconds since 1970) as a property list writes it: "2026-12-30T21:00:00Z"
static void signed_time(int64_t seconds, char text[32])
{
	int64_t days = seconds / 86400, rest = seconds % 86400;
	// (the calendar from 1 March of the year 0 on, in spans of 400 years)
	int64_t z = days + 719468, era = z / 146097, of_era = z - era * 146097;
	int64_t year = (of_era - of_era / 1460 + of_era / 36524 - of_era / 146096) / 365, of_year = of_era - (365 * year + year / 4 - year / 100);
	int64_t shifted = (5 * of_year + 2) / 153, day = of_year - (153 * shifted + 2) / 5 + 1, month = shifted < 10 ? shifted + 3 : shifted - 9;
	snprintf(text, 32, "%04d-%02d-%02dT%02d:%02d:%02dZ", (int) (year + era * 400 + (month <= 2)), (int) month, (int) day, (int) (rest / 3600), (int) (rest / 60 % 60), (int) (rest % 60));
}

// Whom a signature must have a profile from, to ask for more than what's free: anybody but Apple
static bool signed_by_apple(const struct signed_file* is)
{
	if (!is->signature)
		return false;
	static const char* const others[] = { "Developer ID Application: ", "Apple Development: ", "Mac Developer: ", "Apple Distribution: ", "3rd Party Mac Developer Application: ",
		"iPhone Developer: ", "iPhone Distribution: " };
	size_t length = signed_big32(is->signature + 4) - 8;
	for (unsigned i = 0; i < sizeof(others) / sizeof(others[0]); i++)
		if (signed_contains(is->signature + 8, length, others[i], strlen(others[i])))
			return false;
	return signed_contains(is->signature + 8, length, "Apple Root CA", 13);
}

// ---- the second form of the entitlements, DER: [application 16] { INTEGER 1, [context 16] { { key, value }... } }, or as older
// ones have it a SET of the pairs alone

// The tag and the length of what is at *p; *p: past them. False: it isn't whole.
static bool signed_der_next(const uint8_t** p, const uint8_t* end, uint8_t* tag, size_t* length)
{
	if (end - *p < 2)
		return false;
	*tag = (*p)[0];
	uint32_t first = (*p)[1], more = first & 0x80 ? first & 0x7f : 0;
	*p += 2;
	if (more > 4 || (first & 0x80 && !more) || (size_t) (end - *p) < more)
		return false;
	*length = more ? 0 : first;
	while (more--)
		*length = *length << 8 | *(*p)++;
	return *length <= (size_t) (end - *p);
}

struct signed_writer { char* to; size_t room, used; }; // (used > room: it had no room)

static void signed_write(struct signed_writer* out, const char* text, size_t length)
{
	if (out->used <= out->room && length <= out->room - out->used)
		memcpy(out->to + out->used, text, length);
	else
		out->used = out->room + 1;
	if (out->used <= out->room)
		out->used += length;
}

static void signed_write_text(struct signed_writer* out, const uint8_t* text, size_t length)
{
	for (size_t i = 0; i < length; i++)
	{
		const char* as = text[i] == '<' ? "&lt;" : text[i] == '>' ? "&gt;" : text[i] == '&' ? "&amp;" : NULL;
		signed_write(out, as ? as : (const char*) text + i, as ? strlen(as) : 1);
	}
}

static bool signed_der_value(const uint8_t** p, const uint8_t* end, struct signed_writer* out, int depth);

static bool signed_der_pairs(const uint8_t* p, const uint8_t* end, struct signed_writer* out, int depth)
{
	if (p == end)
	{
		signed_write(out, "<dict/>", 7);
		return true;
	}
	signed_write(out, "<dict>", 6);
	while (p < end)
	{
		uint8_t tag;
		size_t length;
		if (!signed_der_next(&p, end, &tag, &length) || tag != 0x30 /* SEQUENCE */)
			return false;
		const uint8_t* pair_end = p + length;
		if (!signed_der_next(&p, pair_end, &tag, &length) || tag != 0x0c /* UTF8String */)
			return false;
		signed_write(out, "<key>", 5);
		signed_write_text(out, p, length);
		signed_write(out, "</key>", 6);
		p += length;
		if (!signed_der_value(&p, pair_end, out, depth) || p != pair_end)
			return false;
	}
	signed_write(out, "</dict>", 7);
	return true;
}

static bool signed_der_value(const uint8_t** p, const uint8_t* end, struct signed_writer* out, int depth)
{
	uint8_t tag;
	size_t length;
	if (depth > 16 || !signed_der_next(p, end, &tag, &length))
		return false;
	const uint8_t* value = *p;
	*p += length;
	if (tag == 0x01 /* BOOLEAN */ && length == 1)
		signed_write(out, *value ? "<true/>" : "<false/>", *value ? 7 : 8);
	else if (tag == 0x02 /* INTEGER */ && length > 0 && length <= 8)
	{
		int64_t number = (int8_t) value[0];
		for (size_t i = 1; i < length; i++)
			number = (int64_t) ((uint64_t) number << 8 | value[i]);
		char text[48];
		snprintf(text, sizeof(text), "<integer>%lld</integer>", (long long) number);
		signed_write(out, text, strlen(text));
	}
	else if (tag == 0x0c /* UTF8String */)
	{
		signed_write(out, "<string>", 8);
		signed_write_text(out, value, length);
		signed_write(out, "</string>", 9);
	}
	else if (tag == 0x30 /* SEQUENCE: an array */)
	{
		signed_write(out, length ? "<array>" : "<array/>", length ? 7 : 8);
		while (value < *p)
			if (!signed_der_value(&value, *p, out, depth + 1))
				return false;
		signed_write(out, "</array>", length ? 8 : 0);
	}
	else if (tag == 0xb0 || tag == 0x31 /* a dictionary */)
		return signed_der_pairs(value, *p, out, depth + 1);
	else
		return false;
	return true;
}

// The entitlements in DER as the property list says them; an empty text: they can't be read.
static struct signed_text signed_list_of_der(const uint8_t* blob, char* to, size_t room)
{
	struct signed_text none = { NULL, NULL };
	struct signed_writer out = { to, room, 0 };
	const uint8_t* p = blob + 8;
	const uint8_t* end = blob + signed_big32(blob + 4);
	uint8_t tag;
	size_t length;
	if (!signed_der_next(&p, end, &tag, &length) || (tag != 0x70 && tag != 0x31))
		return none;
	end = p + length;
	if (tag == 0x70 && (!signed_der_next(&p, end, &tag, &length) || tag != 0x02 || length != 1 || *p++ != 1
		|| !signed_der_next(&p, end, &tag, &length) || tag != 0xb0 || p + length != end))
		return none;
	if (!signed_der_pairs(p, end, &out, 0) || out.used > room)
		return none;
	return (struct signed_text) { to, to + out.used };
}

// The first entitlement that a program asks for and may not have; false: there is none. list: what it asks for; profile: its app's embedded one, or an
// empty text; now: the time as a profile writes it ("2026-12-30T21:00:00Z"); why: said about the profile.
static bool signed_list_refused(const struct signed_file* is, struct signed_text list, struct signed_text profile, const char* now, struct signed_text* refused, const char** why)
{
	struct signed_text wanted, all, allowed = { NULL, NULL };
	if (!signed_dictionary(list, &wanted))
		return false;
	*why = is->signature ? "there is no profile" : "it is signed ad hoc";
	struct signed_tag tag, allowed_tag;
	struct signed_text key, value, allowed_value;
	bool covers = false;
	if (is->signature && profile.from < profile.to)
	{
		// (a profile is a property list in a CMS envelope, in one piece)
		const char* from = profile.from;
		while (from && from + 6 < profile.to && memcmp(from, "<plist", 6) != 0)
			from = memchr(from + 1, '<', profile.to - from - 1);
		if (from && from + 6 < profile.to && signed_dictionary((struct signed_text) { from, profile.to }, &all))
		{
			bool ours = false;
			if (signed_look_up(all, signed_name("DeveloperCertificates"), &tag, &value))
			{
				const char* p = value.from;
				struct signed_text one;
				while (!ours && signed_next_element(&p, value.to, &tag, &one))
					ours = signed_by_certificate(is->signature + 8, signed_big32(is->signature + 4) - 8, one);
			}
			if (!ours)
				*why = "its profile is for another certificate";
			else if (!signed_look_up(all, signed_name("ExpirationDate"), &tag, &value) || value.to - value.from != 20 || memcmp(value.from, now, 20) < 0)
				*why = "its profile has expired";
			else if (!signed_true(all, "ProvisionsAllDevices"))
				*why = "its profile isn't for this computer";
			else if (!signed_look_up(all, signed_name("Entitlements"), &tag, &allowed))
				*why = "its profile has no entitlements";
			else
			{
				*why = "its profile doesn't cover it";
				covers = signed_tag_is(&tag, "dict");
			}
		}
		else
			*why = "its profile can't be read";
	}
	for (const char* p = wanted.from; signed_next_pair(&p, wanted.to, &key, &tag, &value); )
	{
		if (signed_entitlement_is_free(key))
			continue;
		if (covers && signed_look_up(allowed, key, &allowed_tag, &allowed_value) && signed_value_allowed(&tag, value, &allowed_tag, allowed_value))
			continue;
		*refused = key;
		return true;
	}
	return false;
}

// The same for both forms, of which each must be allowed (a Mac goes by the second one where there is one, and codesign writes
// the same into both). to: room for the second one as a list, SIGNED_ROOM(is) bytes; `refused` may be in it.
#define SIGNED_ROOM(is) ((is)->second_entitlements ? 64 + 9 * (size_t) signed_big32((is)->second_entitlements + 4) : 0) // (`0c 00` is 17 characters)
static bool signed_entitlement_refused(const struct signed_file* is, struct signed_text profile, const char* now, char* to, struct signed_text* refused, const char** why)
{
	if ((!is->entitlements && !is->second_entitlements) || signed_by_apple(is))
		return false;
	if (is->second_entitlements)
	{
		struct signed_text list = signed_list_of_der(is->second_entitlements, to, to ? SIGNED_ROOM(is) : 0);
		if (!list.from)
		{
			*refused = signed_name("(its entitlements in DER)");
			*why = "they can't be read";
			return true;
		}
		if (signed_list_refused(is, list, profile, now, refused, why))
			return true;
	}
	struct signed_text list = { NULL, NULL };
	if (is->entitlements)
		list = (struct signed_text) { (const char*) is->entitlements + 8, (const char*) is->entitlements + signed_big32(is->entitlements + 4) };
	return list.from && signed_list_refused(is, list, profile, now, refused, why);
}
