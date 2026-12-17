// SPDX-License-Identifier: GPL-2.0-or-later
/* R1 Web Rescue backend for XR1710G. Strictly limited to UBI vol 1/2/6/8.
 * Never touches mtd0..3 (bootloader/uenv/dsd/chainloader), factory, or provisioning. */
#define _GNU_SOURCE
#include "ab_admit.h"
#include "ab_env.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <libfdt.h>
#include <libubi.h>
#include <openssl/evp.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

enum { ENV_LEBS = 9, ENV_VOLUME_BYTES = ENV_LEBS * 126976 };

/* Reuse tar bundle parser from ab_cli.c */
#define XR_CLI_TEST
#include "ab_cli.c"

static bool attr_eq(const char *fmt, int id, const char *want)
{
	char path[128], buf[64];
	int n = snprintf(path, sizeof(path), fmt, id);
	if (n < 0 || (size_t)n >= sizeof(path)) return false;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) return false;
	ssize_t r = read(fd, buf, sizeof(buf));
	close(fd);
	return r == (ssize_t)strlen(want) && !memcmp(buf, want, (size_t)r);
}

static bool json_esc(const char *src, char *dst, size_t cap)
{
	size_t o = 0;
	for (size_t i = 0; src[i]; i++) {
		unsigned char c = (unsigned char)src[i];
		if (c == '"' || c == '\\') {
			if (o + 2 >= cap) return false;
			dst[o++] = '\\';
			dst[o++] = (char)c;
		} else if (c >= 0x20 && c < 0x7f) {
			if (o + 1 >= cap) return false;
			dst[o++] = (char)c;
		}
	}
	dst[o] = 0;
	return true;
}

static int jerr(const char *msg)
{
	char esc[384] = {0};
	json_esc(msg, esc, sizeof(esc));
	printf("{\"ok\":false,\"error\":\"%s\"}\n", esc);
	return 1;
}

static int find_rescue_mtd(void)
{
	for (int i = 0; i < 16; i++) {
		if ((attr_eq("/sys/class/mtd/mtd%d/name", i, "xr-rescue\n") ||
		     attr_eq("/sys/class/mtd/mtd%d/name", i, "ubi\n")) &&
		    attr_eq("/sys/class/mtd/mtd%d/offset", i, "7340032\n") &&
		    attr_eq("/sys/class/mtd/mtd%d/size", i, "460324864\n"))
			return i;
	}
	return -1;
}

static libubi_t open_verified_ubi(char *err, size_t errlen)
{
	int mtd = find_rescue_mtd();
	if (mtd < 0) {
		snprintf(err, errlen, "UBI MTD partition (xr-rescue/ubi @ 0x700000) not found");
		return NULL;
	}
	if (access("/sys/class/ubi/ubi0", F_OK) != 0) {
		pid_t pid = fork();
		if (pid == 0) {
			char mnum[16];
			snprintf(mnum, sizeof(mnum), "%d", mtd);
			int dn = open("/dev/null", O_RDWR);
			if (dn >= 0) { dup2(dn, 1); dup2(dn, 2); close(dn); }
			execl("/bin/ubiattach", "ubiattach", "-m", mnum, "-d", "0", (char *)NULL);
			_exit(127);
		}
		int st = 0;
		if (pid < 0 || waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
			snprintf(err, errlen, "ubiattach failed on mtd%d", mtd);
			return NULL;
		}
	}
	libubi_t ubi = libubi_open();
	struct ubi_dev_info d;
	if (!ubi || ubi_get_dev_info1(ubi, 0, &d) || d.mtd_num != mtd ||
	    d.leb_size != 126976 || d.min_io_size != 2048) {
		if (ubi) libubi_close(ubi);
		snprintf(err, errlen, "UBI geometry mismatch");
		return NULL;
	}
	return ubi;
}

static int open_vol_checked(libubi_t ubi, const char *name, int want_id, int want_type,
			    int want_lebs, bool writing, struct ubi_vol_info *vout)
{
	struct ubi_vol_info v;
	if (ubi_get_vol_info1_nm(ubi, 0, name, &v) || v.vol_id != want_id ||
	    v.type != want_type || v.rsvd_lebs != want_lebs || v.leb_size != 126976 ||
	    v.corrupted)
		return -1;
	char path[64];
	snprintf(path, sizeof(path), "/dev/ubi0_%d", v.vol_id);
	int fd = open(path, (writing ? O_RDWR : O_RDONLY) | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return -1;
	struct stat st;
	if (fstat(fd, &st) || !S_ISCHR(st.st_mode) ||
	    st.st_rdev != makedev(v.major, v.minor)) {
		close(fd);
		return -1;
	}
	if (vout) *vout = v;
	return fd;
}

static int read_vol_bytes(libubi_t ubi, const char *name, int want_id, int want_type,
			  int want_lebs, void *buf, size_t len)
{
	int fd = open_vol_checked(ubi, name, want_id, want_type, want_lebs, false, NULL);
	if (fd < 0) return -1;
	int rc = read_exact(fd, buf, len);
	close(fd);
	return rc;
}

static int write_vol_bytes(libubi_t ubi, const char *name, int want_id, int want_type,
			   int want_lebs, const void *buf, size_t len)
{
	int fd = open_vol_checked(ubi, name, want_id, want_type, want_lebs, true, NULL);
	if (fd < 0) return -1;
	if (ubi_update_start(ubi, fd, (long long)len)) { close(fd); return -1; }
	const unsigned char *p = buf;
	size_t left = len;
	while (left) {
		ssize_t n = write(fd, p, left);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { close(fd); return -1; }
		p += n;
		left -= (size_t)n;
	}
	return close(fd);
}

static void seal_env(struct raw_env *e)
{
	uint32_t c = crc32(0, (const unsigned char *)e->data, sizeof(e->data));
	for (int i = 0; i < 4; i++) e->crc[i] = (uint8_t)(c >> (8 * i));
}

/* Write clean confirmed=<slot> to BOTH ubootenv & ubootenv2, preserving existing non-xr vars when valid. */
static int commit_confirmed_both(libubi_t ubi, char slot, char *err, size_t errlen)
{
	struct raw_env cur[2], e1, e2, chk;
	struct record pair[2], clean = {.stable = slot};
	bool have_pair = !read_vol_bytes(ubi, "ubootenv", 1, UBI_DYNAMIC_VOLUME, ENV_LEBS, &cur[0], ENV_BYTES) &&
			 !read_vol_bytes(ubi, "ubootenv2", 2, UBI_DYNAMIC_VOLUME, ENV_LEBS, &cur[1], ENV_BYTES);
	int sel = have_pair ? env_pair(cur, pair) : -1;

	if (sel >= 0) {
		if (env_next(cur + sel, &clean, &e1) || env_next(&e1, &clean, &e2)) {
			snprintf(err, errlen, "env_next failed");
			return -1;
		}
		int first_vol = sel ? 1 : 2;
		int second_vol = sel ? 2 : 1;
		const char *first_nm = sel ? "ubootenv" : "ubootenv2";
		const char *second_nm = sel ? "ubootenv2" : "ubootenv";
		if (write_vol_bytes(ubi, first_nm, first_vol, UBI_DYNAMIC_VOLUME, ENV_LEBS, &e1, ENV_BYTES) ||
		    read_vol_bytes(ubi, first_nm, first_vol, UBI_DYNAMIC_VOLUME, ENV_LEBS, &chk, ENV_BYTES) ||
		    memcmp(&e1, &chk, ENV_BYTES) ||
		    write_vol_bytes(ubi, second_nm, second_vol, UBI_DYNAMIC_VOLUME, ENV_LEBS, &e2, ENV_BYTES) ||
		    read_vol_bytes(ubi, second_nm, second_vol, UBI_DYNAMIC_VOLUME, ENV_LEBS, &chk, ENV_BYTES) ||
		    memcmp(&e2, &chk, ENV_BYTES)) {
			snprintf(err, errlen, "failed to write/verify mirrored ubootenv");
			return -1;
		}
	} else {
		/* Emergency synthesis when BOTH env copies were damaged/blank. */
		memset(&e1, 0, sizeof(e1));
		int off = snprintf(e1.data, sizeof(e1.data),
				   "bootcmd=xrboot%cxr_layout=ab1%cxr_confirmed=%c",
				   0, 0, slot);
		if (off <= 0) { snprintf(err, errlen, "env synth failed"); return -1; }
		e1.serial = 1;
		seal_env(&e1);
		e2 = e1;
		e2.serial = 2;
		seal_env(&e2);
		if (write_vol_bytes(ubi, "ubootenv", 1, UBI_DYNAMIC_VOLUME, ENV_LEBS, &e1, ENV_BYTES) ||
		    write_vol_bytes(ubi, "ubootenv2", 2, UBI_DYNAMIC_VOLUME, ENV_LEBS, &e2, ENV_BYTES) ||
		    read_vol_bytes(ubi, "ubootenv", 1, UBI_DYNAMIC_VOLUME, ENV_LEBS, &chk, ENV_BYTES) ||
		    memcmp(&e1, &chk, ENV_BYTES) ||
		    read_vol_bytes(ubi, "ubootenv2", 2, UBI_DYNAMIC_VOLUME, ENV_LEBS, &chk, ENV_BYTES) ||
		    memcmp(&e2, &chk, ENV_BYTES)) {
			snprintf(err, errlen, "failed to synthesize clean ubootenv pair");
			return -1;
		}
	}
	return 0;
}

static int verify_existing_fit(libubi_t ubi, char slot, char *err, size_t errlen)
{
	const char *nm = slot == 'a' ? "fit_a" : "fit_b";
	int vid = slot == 'a' ? 6 : 8;
	struct ubi_vol_info v;
	int fd = open_vol_checked(ubi, nm, vid, UBI_STATIC_VOLUME, 529, false, &v);
	if (fd < 0 || v.data_bytes < 4096 || v.data_bytes > 64LL * 1024 * 1024) {
		if (fd >= 0) close(fd);
		snprintf(err, errlen, "%s volume missing, corrupted, or invalid size", nm);
		return -1;
	}
	unsigned char *buf = malloc((size_t)v.data_bytes);
	if (!buf) { close(fd); snprintf(err, errlen, "oom"); return -1; }
	int rc = read_exact(fd, buf, (size_t)v.data_bytes);
	close(fd);
	if (rc || ab_check_fit(buf, (size_t)v.data_bytes, slot)) {
		free(buf);
		snprintf(err, errlen, "%s failed FIT/SHA-256/DTB slot binding verification", nm);
		return -1;
	}
	free(buf);
	return 0;
}

static int cmd_status(void)
{
	char err[256] = {0};
	libubi_t ubi = open_verified_ubi(err, sizeof(err));
	if (!ubi) return jerr(err);

	struct ubi_dev_info d = {0};
	ubi_get_dev_info1(ubi, 0, &d);

	struct raw_env raw[2];
	struct record pair[2];
	bool env_ok = false, env_agreed = false;
	int serials[2] = {-1, -1};
	if (!read_vol_bytes(ubi, "ubootenv", 1, UBI_DYNAMIC_VOLUME, ENV_LEBS, &raw[0], ENV_BYTES) &&
	    !read_vol_bytes(ubi, "ubootenv2", 2, UBI_DYNAMIC_VOLUME, ENV_LEBS, &raw[1], ENV_BYTES)) {
		serials[0] = raw[0].serial;
		serials[1] = raw[1].serial;
		if (env_pair(raw, pair) >= 0) {
			env_ok = true;
			env_agreed = pair[0].stable == pair[1].stable &&
				     pair[0].pending == pair[1].pending &&
				     pair[0].tries == pair[1].tries;
		}
	}

	struct ubi_vol_info va = {0}, vb = {0};
	bool a_ok = !ubi_get_vol_info1_nm(ubi, 0, "fit_a", &va) && va.vol_id == 6 && !va.corrupted;
	bool b_ok = !ubi_get_vol_info1_nm(ubi, 0, "fit_b", &vb) && vb.vol_id == 8 && !vb.corrupted;
	libubi_close(ubi);

	printf("{\"ok\":true,\"mode\":\"r1-web-rescue\",\"bad_pebs\":%d,\"avail_lebs\":%d,"
	       "\"env\":{\"valid\":%s,\"agreed\":%s,\"serials\":[%d,%d],"
	       "\"confirmed\":\"%s\",\"pending\":\"%s\",\"tries\":\"%s\"},"
	       "\"slots\":{\"a\":{\"ok\":%s,\"bytes\":%lld},\"b\":{\"ok\":%s,\"bytes\":%lld}}}\n",
	       d.bad_count, d.avail_lebs,
	       env_ok ? "true" : "false", env_agreed ? "true" : "false", serials[0], serials[1],
	       (env_ok && pair[0].stable) ? (pair[0].stable == 'a' ? "a" : "b") : "",
	       (env_ok && pair[0].pending) ? (pair[0].pending == 'a' ? "a" : "b") : "",
	       (env_ok && pair[0].tries) ? (pair[0].tries == '1' ? "1" : "0") : "",
	       a_ok ? "true" : "false", a_ok ? va.data_bytes : 0LL,
	       b_ok ? "true" : "false", b_ok ? vb.data_bytes : 0LL);
	return 0;
}

static int cmd_boot(char slot)
{
	if (slot != 'a' && slot != 'b') return jerr("invalid slot (must be a or b)");
	char err[256] = {0};
	libubi_t ubi = open_verified_ubi(err, sizeof(err));
	if (!ubi) return jerr(err);
	if (verify_existing_fit(ubi, slot, err, sizeof(err)) ||
	    commit_confirmed_both(ubi, slot, err, sizeof(err))) {
		libubi_close(ubi);
		return jerr(err);
	}
	libubi_close(ubi);
	printf("{\"ok\":true,\"action\":\"boot\",\"confirmed\":\"%c\"}\n", slot);
	return 0;
}

static int cmd_flash(char slot, const char *bundle_path)
{
	if (slot != 'a' && slot != 'b') return jerr("invalid slot (must be a or b)");
	unsigned char pubkey[33];
	int kfd = open("/etc/xr-ab.pub", O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	struct stat kst;
	bool kok = kfd >= 0 && !fstat(kfd, &kst) && S_ISREG(kst.st_mode) &&
		   kst.st_size == 32 && read(kfd, pubkey, sizeof(pubkey)) == 32;
	if (kfd >= 0) close(kfd);
	if (!kok) return jerr("embedded /etc/xr-ab.pub missing or invalid");

	struct bundle b;
	char err[256] = {0};
	if (load_bundle_tar(bundle_path, slot, &b, err, sizeof(err)))
		return jerr(err);

	struct image img = {.slot = slot, .bytes = (uint32_t)b.fit_len};
	unsigned olen = 0;
	if (EVP_Digest(b.fit, b.fit_len, img.sha, &olen, EVP_sha256(), NULL) != 1 || olen != 32 ||
	    ab_admit(pubkey, &b.permit, &img, b.fit, b.fit_len)) {
		bundle_free(&b);
		return jerr("Ed25519 signature or FIT/DTB verification failed");
	}

	libubi_t ubi = open_verified_ubi(err, sizeof(err));
	if (!ubi) { bundle_free(&b); return jerr(err); }

	const char *nm = slot == 'a' ? "fit_a" : "fit_b";
	int vid = slot == 'a' ? 6 : 8;
	unsigned char *check = malloc(b.fit_len);
	if (!check) { libubi_close(ubi); bundle_free(&b); return jerr("oom"); }

	if (write_vol_bytes(ubi, nm, vid, UBI_STATIC_VOLUME, 529, b.fit, b.fit_len) ||
	    read_vol_bytes(ubi, nm, vid, UBI_STATIC_VOLUME, 529, check, b.fit_len) ||
	    memcmp(b.fit, check, b.fit_len)) {
		free(check);
		libubi_close(ubi);
		bundle_free(&b);
		return jerr("UBI write or readback mismatch on target FIT");
	}
	free(check);
	bundle_free(&b);

	if (commit_confirmed_both(ubi, slot, err, sizeof(err))) {
		libubi_close(ubi);
		return jerr(err);
	}
	libubi_close(ubi);
	printf("{\"ok\":true,\"action\":\"flash\",\"confirmed\":\"%c\",\"bytes\":%u}\n", slot, img.bytes);
	return 0;
}

static int cmd_flash_stdin(char slot, const char *len_str)
{
	if (slot != 'a' && slot != 'b') return jerr("invalid slot (must be a or b)");
	char *end = NULL;
	unsigned long long len = strtoull(len_str, &end, 10);
	if (!end || *end || len < 4096 || len > 140ULL * 1024 * 1024)
		return jerr("invalid upload content-length");
	const char *tmp = "/tmp/rescue-upload.tar";
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) return jerr("cannot create temp upload file");
	unsigned char buf[65536];
	unsigned long long left = len;
	while (left) {
		size_t chunk = left > sizeof(buf) ? sizeof(buf) : (size_t)left;
		if (read_exact(STDIN_FILENO, buf, chunk)) {
			close(fd);
			unlink(tmp);
			return jerr("truncated upload stream");
		}
		size_t off = 0;
		while (off < chunk) {
			ssize_t w = write(fd, buf + off, chunk - off);
			if (w < 0 && errno == EINTR) continue;
			if (w <= 0) {
				close(fd);
				unlink(tmp);
				return jerr("temp upload write failed");
			}
			off += (size_t)w;
		}
		left -= chunk;
	}
	if (close(fd)) { unlink(tmp); return jerr("temp upload close failed"); }
	int rc = cmd_flash(slot, tmp);
	unlink(tmp);
	return rc;
}

int main(int argc, char **argv)
{
	if (argc < 2) return jerr("usage: xr-rescue status|boot <a|b>|flash <a|b> <bundle.tar>|flash-stdin <a|b> <bytes>|reboot");
	if (!strcmp(argv[1], "status")) return cmd_status();
	if (!strcmp(argv[1], "boot") && argc >= 3 && strlen(argv[2]) == 1)
		return cmd_boot(argv[2][0]);
	if (!strcmp(argv[1], "flash") && argc >= 4 && strlen(argv[2]) == 1)
		return cmd_flash(argv[2][0], argv[3]);
	if (!strcmp(argv[1], "flash-stdin") && argc >= 4 && strlen(argv[2]) == 1)
		return cmd_flash_stdin(argv[2][0], argv[3]);
	if (!strcmp(argv[1], "reboot")) {
		printf("{\"ok\":true,\"action\":\"reboot\"}\n");
		fflush(stdout);
		if (fork() == 0) {
			close(STDIN_FILENO);
			close(STDOUT_FILENO);
			close(STDERR_FILENO);
			sleep(1);
			sync();
			execl("/bin/reboot", "reboot", "-f", (char *)NULL);
			_exit(1);
		}
		return 0;
	}
	return jerr("invalid command");
}
