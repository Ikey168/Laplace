/* A program that destroys its evidence: a benign stand-in for a malware
 * stage, for tests/qemu/targets_gate.py. It decrypts a config (RC4) into a
 * fresh page, sends a beacon built from it to a server on 127.0.0.1 (its own
 * child), then zeroes the config and exits.
 *
 * The page is mapped and filled with no system call in between, so its bytes
 * change twice in one segment: when mmap makes them readable, and when the
 * decryption stores them. watch_last_write must find the second, and flip()'s
 * store that puts a value back.
 */

#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PORT 7100
#define CONFIG_LEN 32

static const unsigned char key[8] = "laplace!";
/* RC4(key, "/gate?campaign=mock-0001&t=s3cr3") */
static const unsigned char blob[CONFIG_LEN] = {
    0xd5, 0xe8, 0x0b, 0xcb, 0xd0, 0xd8, 0xbd, 0x04, 0xa0, 0x88, 0xd3, 0xeb, 0xdf, 0xe1, 0x90, 0xa4,
    0xe5, 0xfe, 0x38, 0x75, 0x1c, 0x30, 0x64, 0xfb, 0xf4, 0x14, 0xb5, 0xb5, 0xad, 0x3f, 0x89, 0xa8,
};

unsigned char* g_config;   /* the gate reads where the config was */

__attribute__((noinline)) void decrypt(unsigned char* out, const unsigned char* in, int n) {
    unsigned char s[256], t;
    int i, j = 0;
    for (i = 0; i < 256; i++) s[i] = (unsigned char)i;
    for (i = 0; i < 256; i++) {
        j = (j + s[i] + key[i % 8]) & 255;
        t = s[i]; s[i] = s[j]; s[j] = t;
    }
    i = j = 0;
    for (int k = 0; k < n; k++) {
        i = (i + 1) & 255;
        j = (j + s[i]) & 255;
        t = s[i]; s[i] = s[j]; s[j] = t;
        out[k] = in[k] ^ s[(s[i] + s[j]) & 255];
    }
}

/* A value that changes and changes back with no system call in between. */
volatile int g_flip = 7;

__attribute__((noinline)) void flip(void) {
    g_flip = 9;
    g_flip = 7;
}

static int serve(int ls) {
    char b[256];
    int c = accept(ls, 0, 0);
    if (c < 0 || recv(c, b, sizeof(b), 0) <= 0) return 1;
    return send(c, "204", 3, 0) == 3 ? 0 : 2;
}

int main(void) {
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons(PORT) };
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int ls = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(ls, (struct sockaddr*)&a, sizeof(a)) || listen(ls, 1)) return 10;
    pid_t child = fork();
    if (child < 0) return 11;
    if (child == 0) _exit(serve(ls));
    close(ls);

    unsigned id;
    struct timespec now;
    if (getrandom(&id, sizeof(id), 0) != sizeof(id)) return 12;
    clock_gettime(CLOCK_REALTIME, &now);

    g_config = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (g_config == MAP_FAILED) return 13;
    decrypt(g_config, blob, CONFIG_LEN);
    flip();

    char msg[128], reply[8];
    int n = snprintf(msg, sizeof(msg), "GET %.*s id=%08x at=%ld.%09ld\r\n", CONFIG_LEN, (char*)g_config, id,
                     (long)now.tv_sec, now.tv_nsec);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(s, (struct sockaddr*)&a, sizeof(a)) || send(s, msg, (size_t)n, 0) != n) return 14;
    ssize_t got = recv(s, reply, sizeof(reply), 0);
    close(s);

    explicit_bzero(msg, sizeof(msg));
    explicit_bzero(g_config, CONFIG_LEN);
    int st = 0;
    waitpid(child, &st, 0);
    printf("wiped: beacon answered with %zd bytes, server %d, config zeroed\n", got, WEXITSTATUS(st));
    return 0;
}
