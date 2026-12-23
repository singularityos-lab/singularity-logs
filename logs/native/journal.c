#define _GNU_SOURCE

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define MATCH_SEPARATOR 31
#define OPEN_LOCAL_ONLY 1
#define OPEN_CURRENT_USER 8

struct journal_library {
	int (*open)(void **journal, int flags);
	void (*close)(void *journal);
	int (*next)(void *journal);
	int (*previous)(void *journal);
	int (*seek_head)(void *journal);
	int (*seek_tail)(void *journal);
	int (*get_realtime_usec)(void *journal, uint64_t *usec);
	void (*restart_data)(void *journal);
	int (*enumerate_data)(void *journal, const void **data, size_t *length);
	int (*add_match)(void *journal, const void *data, size_t size);
	void (*flush_matches)(void *journal);
	int (*query_unique)(void *journal, const char *field);
	int (*enumerate_unique)(void *journal, const void **data, size_t *length);
	int (*wait)(void *journal, uint64_t timeout);
	int loaded;
};

/* Must keep the layout of SintyLogEntry in sinty-system/v1.h. */
struct sealed_entry {
	uint64_t realtime_usec;
	uint64_t monotonic_usec;
	uint64_t seq;
	int32_t pid;
	uint8_t priority;
	uint8_t reserved[3];
	char boot_id[40];
	char identifier[64];
	char unit[128];
	char message[2048];
};

struct sealed_library {
	int (*read)(const char *key, const char *ring, const char *cold,
		    const char *dictionary, uint32_t boots, void **entries);
	size_t (*count)(const void *entries);
	const struct sealed_entry *(*at)(const void *entries, size_t index);
	void (*release)(void *entries);
	int loaded;
};

struct output {
	char *data;
	size_t length;
	size_t capacity;
	int failed;
};

static struct journal_library journal_library;
static struct sealed_library sealed_library;
static pthread_once_t journal_once = PTHREAD_ONCE_INIT;
static pthread_once_t sealed_once = PTHREAD_ONCE_INIT;

static void
journal_load(void)
{
	void *handle = dlopen("libsystemd.so.0", RTLD_NOW | RTLD_LOCAL);
	struct journal_library *library = &journal_library;

	if (!handle)
		return;
	*(void **)&library->open = dlsym(handle, "sd_journal_open");
	*(void **)&library->close = dlsym(handle, "sd_journal_close");
	*(void **)&library->next = dlsym(handle, "sd_journal_next");
	*(void **)&library->previous = dlsym(handle, "sd_journal_previous");
	*(void **)&library->seek_head = dlsym(handle, "sd_journal_seek_head");
	*(void **)&library->seek_tail = dlsym(handle, "sd_journal_seek_tail");
	*(void **)&library->get_realtime_usec = dlsym(handle, "sd_journal_get_realtime_usec");
	*(void **)&library->restart_data = dlsym(handle, "sd_journal_restart_data");
	*(void **)&library->enumerate_data = dlsym(handle, "sd_journal_enumerate_data");
	*(void **)&library->add_match = dlsym(handle, "sd_journal_add_match");
	*(void **)&library->flush_matches = dlsym(handle, "sd_journal_flush_matches");
	*(void **)&library->query_unique = dlsym(handle, "sd_journal_query_unique");
	*(void **)&library->enumerate_unique = dlsym(handle, "sd_journal_enumerate_unique");
	*(void **)&library->wait = dlsym(handle, "sd_journal_wait");
	library->loaded = library->open && library->close && library->next &&
		library->previous && library->seek_head && library->seek_tail &&
		library->get_realtime_usec && library->restart_data &&
		library->enumerate_data && library->add_match &&
		library->flush_matches && library->query_unique &&
		library->enumerate_unique && library->wait;
}

static void
sealed_load(void)
{
	void *handle = dlopen("libsinty-system-core.so.1", RTLD_NOW | RTLD_LOCAL);
	struct sealed_library *library = &sealed_library;

	if (!handle)
		return;
	*(void **)&library->read = dlsym(handle, "sinty_logs_sealed");
	*(void **)&library->count = dlsym(handle, "sinty_logs_entries_count");
	*(void **)&library->at = dlsym(handle, "sinty_logs_entries_at");
	*(void **)&library->release = dlsym(handle, "sinty_logs_entries_free");
	library->loaded = library->read && library->count && library->at && library->release;
}

static int
output_reserve(struct output *out, size_t extra)
{
	size_t capacity = out->capacity ? out->capacity : 4096;
	char *grown;

	if (out->failed)
		return 0;
	while (capacity - out->length < extra)
		capacity *= 2;
	if (capacity == out->capacity)
		return 1;
	grown = realloc(out->data, capacity);
	if (!grown) {
		out->failed = 1;
		return 0;
	}
	out->data = grown;
	out->capacity = capacity;
	return 1;
}

static size_t
valid_sequence(const unsigned char *data, size_t left)
{
	unsigned char lead = data[0];
	unsigned char second = left > 1 ? data[1] : 0;
	size_t length;

	if (lead < 0x80)
		return 1;
	if (lead < 0xc2 || lead > 0xf4)
		return 0;
	length = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
	if (left < length)
		return 0;
	for (size_t index = 1; index < length; index++) {
		if ((data[index] & 0xc0) != 0x80)
			return 0;
	}
	if ((lead == 0xe0 && second < 0xa0) || (lead == 0xed && second > 0x9f) ||
	    (lead == 0xf0 && second < 0x90) || (lead == 0xf4 && second > 0x8f))
		return 0;
	return length;
}

/* Appends a text up to its first NUL, replacing invalid UTF-8, and ends it with a NUL. */
static void
output_text(struct output *out, const void *source, size_t length)
{
	const unsigned char *data = source;
	size_t at = 0;

	length = strnlen(source, length);
	if (!output_reserve(out, length * 3 + 1))
		return;
	while (at < length) {
		size_t size = valid_sequence(data + at, length - at);

		if (size == 0) {
			memcpy(out->data + out->length, "\xef\xbf\xbd", 3);
			out->length += 3;
			at++;
			continue;
		}
		memcpy(out->data + out->length, data + at, size);
		out->length += size;
		at += size;
	}
	out->data[out->length++] = '\0';
}

static void
output_number(struct output *out, uint64_t value)
{
	char digits[24];
	int length = snprintf(digits, sizeof(digits), "%llu", (unsigned long long)value);

	output_text(out, digits, (size_t)length);
}

static char *
output_finish(struct output *out)
{
	output_text(out, "", 0);
	if (out->failed) {
		free(out->data);
		return NULL;
	}
	return out->data;
}

static void *
journal_open(int current_user)
{
	void *journal = NULL;

	pthread_once(&journal_once, journal_load);
	if (!journal_library.loaded)
		return NULL;
	if (journal_library.open(&journal, current_user ? OPEN_CURRENT_USER : OPEN_LOCAL_ONLY) < 0)
		return NULL;
	return journal;
}

static void
journal_apply(void *journal, const char *matches)
{
	while (*matches) {
		const char *end = strchrnul(matches, MATCH_SEPARATOR);

		journal_library.add_match(journal, matches, (size_t)(end - matches));
		matches = *end ? end + 1 : end;
	}
}

static void
journal_entry(void *journal, struct output *out)
{
	uint64_t usec = 0;
	const void *data;
	size_t length;

	journal_library.get_realtime_usec(journal, &usec);
	output_number(out, usec);
	journal_library.restart_data(journal);
	while (journal_library.enumerate_data(journal, &data, &length) > 0) {
		if (strnlen(data, length) > 0)
			output_text(out, data, length);
	}
	output_text(out, "", 0);
}

int32_t
singularity_logs_journal_available(void)
{
	struct stat found;
	void *journal;

	if ((stat("/var/log/journal", &found) != 0 || !S_ISDIR(found.st_mode)) &&
	    (stat("/run/log/journal", &found) != 0 || !S_ISDIR(found.st_mode)))
		return 0;
	journal = journal_open(0);
	if (!journal)
		return 0;
	journal_library.close(journal);
	return 1;
}

/* Returns the newest entries first: the time, the fields and an empty text for each, then an empty text. */
char *
singularity_logs_journal_read(int32_t current_user, const char *matches, int32_t limit)
{
	struct output out = { 0 };
	void *journal = journal_open(current_user);

	if (journal) {
		journal_apply(journal, matches);
		journal_library.seek_tail(journal);
		while (limit-- > 0 && journal_library.previous(journal) > 0)
			journal_entry(journal, &out);
		journal_library.close(journal);
	}
	return output_finish(&out);
}

static void
journal_unique(void *journal, const char *field, struct output *out)
{
	size_t prefix = strlen(field) + 1;
	const void *data;
	size_t length;

	if (journal_library.query_unique(journal, field) < 0)
		return;
	while (journal_library.enumerate_unique(journal, &data, &length) > 0) {
		if (length > prefix)
			output_text(out, (const char *)data + prefix, length - prefix);
	}
}

/* Returns the values of a field and an empty text. */
char *
singularity_logs_journal_values(const char *field)
{
	struct output out = { 0 };
	void *journal = journal_open(0);

	if (journal) {
		journal_unique(journal, field, &out);
		journal_library.close(journal);
	}
	return output_finish(&out);
}

/* Returns the id, the first and the last time of each boot, and an empty text. */
char *
singularity_logs_journal_boots(void)
{
	struct output out = { 0 };
	struct output ids = { 0 };
	void *journal = journal_open(0);
	char *list;

	if (journal)
		journal_unique(journal, "_BOOT_ID", &ids);
	list = output_finish(&ids);
	for (char *id = list; id && *id; id += strlen(id) + 1) {
		char match[128];
		uint64_t usec = 0;
		int length = snprintf(match, sizeof(match), "_BOOT_ID=%s", id);

		journal_library.flush_matches(journal);
		journal_library.add_match(journal, match, (size_t)length);
		output_text(&out, id, strlen(id));
		journal_library.seek_head(journal);
		if (journal_library.next(journal) > 0)
			journal_library.get_realtime_usec(journal, &usec);
		output_number(&out, usec);
		usec = 0;
		journal_library.seek_tail(journal);
		if (journal_library.previous(journal) > 0)
			journal_library.get_realtime_usec(journal, &usec);
		output_number(&out, usec);
	}
	free(list);
	if (journal)
		journal_library.close(journal);
	return output_finish(&out);
}

/* Opens the journal after its last entry. */
void *
singularity_logs_journal_follow(int32_t current_user, const char *matches)
{
	void *journal = journal_open(current_user);

	if (!journal)
		return NULL;
	journal_apply(journal, matches);
	journal_library.seek_tail(journal);
	journal_library.previous(journal);
	return journal;
}

/* Waits for new entries and returns them as singularity_logs_journal_read does, the oldest first. */
char *
singularity_logs_journal_wait(void *journal, uint64_t timeout)
{
	struct output out = { 0 };
	int taken = 0;

	journal_library.wait(journal, timeout);
	while (taken++ < 256 && journal_library.next(journal) > 0)
		journal_entry(journal, &out);
	return output_finish(&out);
}

void
singularity_logs_journal_close(void *journal)
{
	journal_library.close(journal);
}

/* Returns every record of a kernel log device and an empty text, or nothing when it cannot be read. */
char *
singularity_logs_kmsg_read(const char *path)
{
	struct output out = { 0 };
	char record[16385];
	int taken = 0;
	int handle = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);

	if (handle < 0)
		return NULL;
	for (;;) {
		ssize_t length = read(handle, record, sizeof(record) - 1);

		if (length < 0 && errno == EPIPE)
			continue;
		if (length < 0 && errno != EAGAIN && !taken) {
			close(handle);
			free(out.data);
			return NULL;
		}
		if (length <= 0)
			break;
		if (record[0]) {
			output_text(&out, record, (size_t)length);
			taken = 1;
		}
	}
	close(handle);
	return output_finish(&out);
}

int32_t
singularity_logs_sealed_supported(void)
{
	pthread_once(&sealed_once, sealed_load);
	return sealed_library.loaded;
}

/* Returns the time, priority, sequence, identifier, message and boot of each entry, then an empty text. */
char *
singularity_logs_sealed_read(const char *key, const char *ring, const char *cold,
			     const char *dictionary, int32_t *code)
{
	struct output out = { 0 };
	void *entries = NULL;
	size_t count;

	*code = -ENOTSUP;
	if (!singularity_logs_sealed_supported())
		return output_finish(&out);
	*code = sealed_library.read(key, ring, cold, dictionary, 0, &entries);
	if (*code < 0)
		return output_finish(&out);
	count = sealed_library.count(entries);
	for (size_t index = 0; index < count; index++) {
		const struct sealed_entry *entry = sealed_library.at(entries, index);

		output_number(&out, entry->realtime_usec);
		output_number(&out, entry->priority);
		output_number(&out, entry->seq);
		output_text(&out, entry->identifier, sizeof(entry->identifier));
		output_text(&out, entry->message, sizeof(entry->message));
		output_text(&out, entry->boot_id, sizeof(entry->boot_id));
	}
	sealed_library.release(entries);
	return output_finish(&out);
}

void
singularity_logs_release(void *data)
{
	free(data);
}
