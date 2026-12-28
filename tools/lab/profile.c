// SPDX-License-Identifier: MIT
// macOS login Keychain. One WPA2-Personal profile, never a Windows file.
#include <CommonCrypto/CommonKeyDerivation.h>
#include <Security/Security.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#define SERVICE "org.aurora-silicon.glassxp.wifi"
#define ACCOUNT "J516c / temporary Windows NT 5"
#define LABELS sizeof(SERVICE)-1, SERVICE, sizeof(ACCOUNT)-1, ACCOUNT

struct profile {
    unsigned char magic[4], length, reserved[3], name[32], pmk[32], end[8];
};
_Static_assert(sizeof(struct profile) == 80, "wire size");

static int read_field(const char *path, unsigned char *buf, size_t cap) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return -1;
    struct stat st;
    int n = -1;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == getuid() &&
        !(st.st_mode & 077) && st.st_size > 0 && st.st_size <= (off_t)cap &&
        read(fd, buf, cap) == st.st_size)
        n = (int)st.st_size;
    close(fd);
    return n;
}

static int save(const char *ssid_file, const char *password_file) {
    struct profile p = {0};
    memcpy(p.magic, "G9W1", 4);
    memcpy(p.end, "G9W1-END", 8);
    unsigned char pass[63] = {0};
    int rc = 1;
    int len = read_field(ssid_file, p.name, sizeof p.name);
    int n = read_field(password_file, pass, sizeof pass);
    if (len < 1 || n < 8 || memchr(p.name, 0, len)) goto done;
    for (int i = 0; i < n; ++i)
        if (pass[i] < 0x20 || pass[i] > 0x7e) goto done;
    p.length = (unsigned char)len;
    if (CCKeyDerivationPBKDF(kCCPBKDF2, (const char *)pass, n, p.name, len,
            kCCPRFHmacAlgSHA1, 4096, p.pmk, sizeof p.pmk) != 0)
        goto done;
    memset_s(pass, sizeof pass, 0, sizeof pass);
    OSStatus err = SecKeychainAddGenericPassword(NULL, LABELS, sizeof p, &p, NULL);
    if (!err) rc = 0;
    else fprintf(stderr, "Could not add profile (%d). Existing profiles are preserved.\n", (int)err);
done:
    memset_s(&p, sizeof p, 0, sizeof p);
    memset_s(pass, sizeof pass, 0, sizeof pass);
    return rc;
}

int main(int argc, char **argv) {
    struct rlimit lim = {0, 0};
    if (setrlimit(RLIMIT_CORE, &lim)) return 1;
    if (argc == 4 && !strcmp(argv[1], "add")) return save(argv[2], argv[3]);
    if (argc != 2) return 2;
    int forget = !strcmp(argv[1], "forget");
    int check = !strcmp(argv[1], "check");
    struct stat out;
    if (!forget && !check && (strcmp(argv[1], "boot-pipe") ||
        fstat(STDOUT_FILENO, &out) || !S_ISFIFO(out.st_mode))) return 2;
    UInt32 size = 0;
    void *data = NULL;
    SecKeychainItemRef ref = NULL;
    OSStatus err = SecKeychainFindGenericPassword(NULL, LABELS, &size, &data, &ref);
    if (err) return 1;
    struct profile *p = data;
    int rc = 1;
    if (p && size == sizeof *p && !memcmp(p->magic, "G9W1", 4) &&
        !memcmp(p->end, "G9W1-END", 8) && p->length && p->length <= sizeof p->name) {
        if (forget) rc = SecKeychainItemDelete(ref) != errSecSuccess;
        else if (check) rc = 0;
        else rc = write(STDOUT_FILENO, data, size) != size;
    }
    if (data) {
        memset_s(data, size, 0, size);
        SecKeychainItemFreeContent(NULL, data);
    }
    if (ref) CFRelease(ref);
    return rc;
}
