// SPDX-License-Identifier: GPL-2.0-or-later
/* Production A/B slot manager for XR1710G. Reuses ab_store/transaction/ab_admit/ab_config. */
#define _GNU_SOURCE
#include "ab_admit.h"
#include "ab_env.h"
#include "ab_health.h"
#include "ab_store.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <libfdt.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/vfs.h>
#include <unistd.h>

extern int media_open_ro(void);
extern int media_reset_data_vol(char slot);
extern int media_data_vol_ok(char slot);
extern int media_fit_info(char slot, long long *bytes, bool *corrupted, bool *updating);
extern int media_read_fit_head(char slot, unsigned char buf[4096]);

struct bundle {
	unsigned char *fit;
	size_t fit_len;
	struct permit permit;
	char manifest[4097];
	bool has_manifest;
};

#ifndef XR_CLI_TEST
static void hex_encode(const uint8_t *in, size_t len, char *out)
{
	static const char hex[] = "0123456789abcdef";
	for (size_t i = 0; i < len; i++) {
		out[2 * i] = hex[in[i] >> 4];
		out[2 * i + 1] = hex[in[i] & 15];
	}
	out[2 * len] = 0;
}
#endif

static bool parse_octal(const char *s, size_t n, uint64_t *out)
{
	uint64_t v = 0;
	size_t i = 0;
	while (i < n && (s[i] == ' ' || s[i] == '\0')) i++;
	if (i == n) { *out = 0; return true; }
	bool any = false;
	for (; i < n && s[i] != '\0' && s[i] != ' '; i++) {
		if (s[i] < '0' || s[i] > '7') return false;
		if (v > (UINT64_MAX >> 3)) return false;
		v = (v << 3) | (uint64_t)(s[i] - '0');
		any = true;
	}
	*out = v;
	return any;
}

static bool tar_checksum_ok(const unsigned char hdr[512])
{
	uint64_t want = 0;
	if (!parse_octal((const char *)hdr + 148, 8, &want)) return false;
	uint64_t sum = 0;
	for (int i = 0; i < 512; i++)
		sum += (i >= 148 && i < 156) ? (unsigned char)' ' : hdr[i];
	return sum == want;
}

static bool all_zero_512(const unsigned char hdr[512])
{
	for (int i = 0; i < 512; i++)
		if (hdr[i]) return false;
	return true;
}

static bool json_object_safe(const char *s, size_t n)
{
	while (n && isspace((unsigned char)*s)) { s++; n--; }
	while (n && isspace((unsigned char)s[n - 1])) n--;
	if (n < 2 || s[0] != '{' || s[n - 1] != '}') return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20 && c != '\n' && c != '\r' && c != '\t') return false;
		if (c == 0x7f) return false;
	}
	return true;
}

static int read_exact(int fd, void *buf, size_t n)
{
	unsigned char *p = buf;
	while (n) {
		ssize_t r = read(fd, p, n);
		if (r < 0 && errno == EINTR) continue;
		if (r <= 0) return -1;
		p += r;
		n -= (size_t)r;
	}
	return 0;
}

static int skip_exact(int fd, uint64_t n)
{
	unsigned char trash[4096];
	while (n) {
		size_t chunk = n > sizeof(trash) ? sizeof(trash) : (size_t)n;
		if (read_exact(fd, trash, chunk)) return -1;
		n -= chunk;
	}
	return 0;
}

static void bundle_free(struct bundle *b)
{
	free(b->fit);
	memset(b, 0, sizeof(*b));
}

/* Stream POSIX/ustar tar and extract only fit_<slot>, fit_<slot>.sig, and manifest.json. */
static int load_bundle_tar(const char *path, char slot, struct bundle *out,
			   char *err, size_t errlen)
{
	memset(out, 0, sizeof(*out));
	if (slot != 'a' && slot != 'b') {
		snprintf(err, errlen, "invalid target slot");
		return -1;
	}
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		snprintf(err, errlen, "cannot open bundle: %s", strerror(errno));
		return -1;
	}
	struct stat st;
	if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 1024 ||
	    st.st_size > 140LL * 1024 * 1024) {
		snprintf(err, errlen, "invalid bundle file size");
		close(fd);
		return -1;
	}
	char want_fit[16], want_sig[16];
	snprintf(want_fit, sizeof(want_fit), "fit_%c", slot);
	snprintf(want_sig, sizeof(want_sig), "fit_%c.sig", slot);
	bool got_fit = false, got_sig = false;

	unsigned char hdr[512];
	while (1) {
		ssize_t r = read(fd, hdr, sizeof(hdr));
		if (r == 0) break;
		if (r < 0 && errno == EINTR) continue;
		if (r != sizeof(hdr)) {
			snprintf(err, errlen, "truncated tar header");
			goto fail;
		}
		if (all_zero_512(hdr)) break;
		if (!tar_checksum_ok(hdr)) {
			snprintf(err, errlen, "corrupt tar header checksum");
			goto fail;
		}
		uint64_t fsz = 0;
		if (!parse_octal((const char *)hdr + 124, 12, &fsz) ||
		    fsz > 64ULL * 1024 * 1024) {
			snprintf(err, errlen, "invalid tar member size");
			goto fail;
		}
		char full[260] = {0};
		char prefix[156] = {0}, name[101] = {0};
		memcpy(name, hdr, 100);
		memcpy(prefix, hdr + 345, 155);
		if (prefix[0]) snprintf(full, sizeof(full), "%s/%s", prefix, name);
		else snprintf(full, sizeof(full), "%s", name);
		const char *rel = full;
		if (!strncmp(rel, "./", 2)) rel += 2;
		char type = (char)hdr[156];
		bool is_reg = (type == '0' || type == '\0');
		uint64_t pad = (512 - (fsz & 511)) & 511;

		if (is_reg && !strcmp(rel, want_fit)) {
			if (got_fit || fsz < 4096 || fsz > 64ULL * 1024 * 1024) {
				snprintf(err, errlen, "duplicate or bad %s size", want_fit);
				goto fail;
			}
			out->fit = malloc((size_t)fsz);
			if (!out->fit) {
				snprintf(err, errlen, "out of memory allocating %llu bytes",
					 (unsigned long long)fsz);
				goto fail;
			}
			if (read_exact(fd, out->fit, (size_t)fsz) || skip_exact(fd, pad)) {
				snprintf(err, errlen, "truncated %s payload", want_fit);
				goto fail;
			}
			out->fit_len = (size_t)fsz;
			got_fit = true;
		} else if (is_reg && !strcmp(rel, want_sig)) {
			if (got_sig || fsz != 64) {
				snprintf(err, errlen, "duplicate or bad %s size", want_sig);
				goto fail;
			}
			if (read_exact(fd, out->permit.signature, 64) || skip_exact(fd, pad)) {
				snprintf(err, errlen, "truncated %s payload", want_sig);
				goto fail;
			}
			got_sig = true;
		} else if (is_reg && !strcmp(rel, "manifest.json")) {
			if (fsz > 0 && fsz <= 4096 && !out->has_manifest) {
				if (read_exact(fd, out->manifest, (size_t)fsz) ||
				    skip_exact(fd, pad)) {
					snprintf(err, errlen, "truncated manifest.json");
					goto fail;
				}
				out->manifest[fsz] = 0;
				if (json_object_safe(out->manifest, (size_t)fsz))
					out->has_manifest = true;
			} else if (skip_exact(fd, fsz + pad)) {
				snprintf(err, errlen, "truncated tar stream");
				goto fail;
			}
		} else {
			if (skip_exact(fd, fsz + pad)) {
				snprintf(err, errlen, "truncated tar member %.64s", rel);
				goto fail;
			}
		}
	}
	close(fd);
	if (!got_fit || !got_sig) {
		snprintf(err, errlen, "bundle missing %s or %s", want_fit, want_sig);
		bundle_free(out);
		return -1;
	}
	return 0;
fail:
	close(fd);
	bundle_free(out);
	return -1;
}

#ifndef XR_CLI_TEST
static bool json_escape(const char *src, char *dst, size_t cap)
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

static char read_dt_slot(void)
{
	char dt[3] = {0};
	int fd = open("/proc/device-tree/chosen/xr-slot", O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	ssize_t n = read(fd, dt, sizeof(dt));
	close(fd);
	return (n == 2 && !dt[1] && (dt[0] == 'a' || dt[0] == 'b')) ? dt[0] : 0;
}

static bool read_cmdline_ticket(char out[33])
{
	char buf[4096];
	FILE *f = fopen("/proc/cmdline", "r");
	if (!f) return false;
	bool ok = fgets(buf, sizeof(buf), f) != NULL;
	fclose(f);
	if (!ok) return false;
	char *p = strstr(buf, "xr_trial=");
	if (!p) return false;
	if (p != buf && !isspace((unsigned char)p[-1])) return false;
	p += 9;
	if (strspn(p, "0123456789abcdef") < 32) return false;
	if (p[32] && !isspace((unsigned char)p[32])) return false;
	memcpy(out, p, 32);
	out[32] = 0;
	return true;
}

static bool ubi_vol_mounted(int vol_id)
{
	char needle[32];
	snprintf(needle, sizeof(needle), "/dev/ubi0_%d", vol_id);
	FILE *f = fopen("/proc/self/mountinfo", "r");
	if (!f) return true;
	char line[2048];
	bool found = false;
	while (fgets(line, sizeof(line), f)) {
		if (strstr(line, needle)) {
			found = true;
			break;
		}
	}
	fclose(f);
	return found;
}

static int write_file_atomic(int dirfd, const char *name, const char *data,
			     size_t len, mode_t mode)
{
	char tmp[96];
	snprintf(tmp, sizeof(tmp), ".%s.new", name);
	unlinkat(dirfd, tmp, 0);
	int fd = openat(dirfd, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
	if (fd < 0) return -1;
	bool ok = write(fd, data, len) == (ssize_t)len && !fchmod(fd, mode) && !fsync(fd);
	if (close(fd) || !ok || renameat(dirfd, tmp, dirfd, name)) {
		unlinkat(dirfd, tmp, 0);
		return -1;
	}
	return 0;
}

static int copy_uci_defaults_whiteouts(int upper_fd)
{
	int etc_fd = openat(upper_fd, "etc", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (etc_fd < 0) return -1;
	if (mkdirat(etc_fd, "uci-defaults", 0755) && errno != EEXIST) {
		close(etc_fd);
		return -1;
	}
	int dst_fd = openat(etc_fd, "uci-defaults", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	close(etc_fd);
	if (dst_fd < 0) return -1;
	if (fchmod(dst_fd, 0755)) {
		close(dst_fd);
		return -1;
	}
	DIR *d = opendir("/overlay/upper/etc/uci-defaults");
	if (!d) {
		/* Not fatal if none exist, though normally 34 exist. */
		close(dst_fd);
		return 0;
	}
	struct dirent *e;
	int rc = 0;
	while ((e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		struct stat st;
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) continue;
		if (S_ISCHR(st.st_mode) && st.st_rdev == makedev(0, 0)) {
			if (mknodat(dst_fd, e->d_name, S_IFCHR | 0000, makedev(0, 0)) &&
			    errno != EEXIST) {
				rc = -1;
				break;
			}
		}
	}
	closedir(d);
	if (!rc && fsync(dst_fd)) rc = -1;
	close(dst_fd);
	return rc;
}

static int stage_inactive_overlay(char target_slot, bool reset_fs, bool keep_config,
				  const char *mode, const char *ticket,
				  const char *manifest_json, char *err, size_t errlen)
{
	int vid = target_slot == 'a' ? 7 : 9;
	const char *dev = target_slot == 'a' ? "ubi0:data_a" : "ubi0:data_b";
	if (ubi_vol_mounted(vid)) {
		snprintf(err, errlen, "target data volume ubi0_%d is mounted", vid);
		return -1;
	}
	if (reset_fs && media_reset_data_vol(target_slot)) {
		snprintf(err, errlen, "failed to reset UBI data_%c volume", target_slot);
		return -1;
	}
	char mnt[] = "/tmp/xr-stage-XXXXXX";
	if (!mkdtemp(mnt)) {
		snprintf(err, errlen, "mkdtemp failed: %s", strerror(errno));
		return -1;
	}
	if (mount(dev, mnt, "ubifs", MS_NOATIME, "")) {
		snprintf(err, errlen, "mount %s failed: %s", dev, strerror(errno));
		rmdir(mnt);
		return -1;
	}
	int mnt_fd = open(mnt, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	int rc = -1;
	if (mnt_fd < 0) {
		snprintf(err, errlen, "open mount failed");
		goto unmount;
	}
	struct statfs sfs;
	struct stat ov_st, mnt_st;
	if (fstatfs(mnt_fd, &sfs) || (unsigned long)sfs.f_type != 0x24051905UL ||
	    stat("/overlay", &ov_st) || fstat(mnt_fd, &mnt_st) ||
	    ov_st.st_dev == mnt_st.st_dev) {
		snprintf(err, errlen, "staged overlay filesystem check failed");
		goto unmount;
	}
	if (reset_fs) {
		if (mkdirat(mnt_fd, "upper", 0755) || mkdirat(mnt_fd, "work", 0755) ||
		    symlinkat("2", mnt_fd, ".fs_state")) {
			snprintf(err, errlen, "failed to initialize overlay dirs");
			goto unmount;
		}
		int upper_fd = openat(mnt_fd, "upper", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (upper_fd < 0 || fchmod(upper_fd, 0755)) {
			if (upper_fd >= 0) close(upper_fd);
			snprintf(err, errlen, "failed to open upper/");
			goto unmount;
		}
		if (keep_config) {
			int etc_fd = open("/etc", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
			if (etc_fd < 0 || ab_config(etc_fd, upper_fd, true)) {
				if (etc_fd >= 0) close(etc_fd);
				close(upper_fd);
				snprintf(err, errlen, "config migration failed (ab_config)");
				goto unmount;
			}
			close(etc_fd);
			if (copy_uci_defaults_whiteouts(upper_fd)) {
				close(upper_fd);
				snprintf(err, errlen, "failed to preserve uci-defaults whiteouts");
				goto unmount;
			}
		}
		close(upper_fd);
		if (manifest_json && manifest_json[0]) {
			(void)write_file_atomic(mnt_fd, ".xr_meta.json", manifest_json,
						strlen(manifest_json), 0644);
		}
	}
	char pol[64];
	int pn = snprintf(pol, sizeof(pol), "%s:%s\n", mode, ticket);
	if (pn <= 0 || (size_t)pn >= sizeof(pol) ||
	    write_file_atomic(mnt_fd, ".xr_trial_policy", pol, (size_t)pn, 0600)) {
		snprintf(err, errlen, "failed to write trial policy");
		goto unmount;
	}
	if (syncfs(mnt_fd)) {
		snprintf(err, errlen, "syncfs failed");
		goto unmount;
	}
	rc = 0;
unmount:
	if (mnt_fd >= 0) close(mnt_fd);
	if (umount2(mnt, 0)) {
		umount2(mnt, MNT_DETACH);
		rc = -1;
	}
	rmdir(mnt);
	return rc;
}

static int ok_authorize(const struct image *img) { (void)img; return 0; }
static int inactive_overlay_ok(char slot)
{
	int vid = slot == 'a' ? 7 : 9;
	return ubi_vol_mounted(vid) || media_data_vol_ok(slot) ? -1 : 0;
}

static void read_openwrt_field(const char *key, char *out, size_t cap)
{
	out[0] = 0;
	FILE *f = fopen("/etc/openwrt_release", "r");
	if (!f) return;
	char line[256];
	size_t klen = strlen(key);
	while (fgets(line, sizeof(line), f)) {
		if (!strncmp(line, key, klen) && line[klen] == '=') {
			char *v = line + klen + 1;
			size_t n = strlen(v);
			while (n && (v[n - 1] == '\n' || v[n - 1] == '\r')) n--;
			if (n >= 2 && (v[0] == '\'' || v[0] == '"') && v[n - 1] == v[0]) {
				v++;
				n -= 2;
			}
			if (n >= cap) n = cap - 1;
			memcpy(out, v, n);
			out[n] = 0;
			break;
		}
	}
	fclose(f);
}

static void read_fit_summary(char slot, char *desc, size_t dcap, uint32_t *ts_out,
			     uint32_t *rootfs_sz_out)
{
	desc[0] = 0;
	*ts_out = 0;
	*rootfs_sz_out = 0;
	unsigned char head[4096];
	if (media_read_fit_head(slot, head)) return;
	if (fdt_check_header(head) || fdt_totalsize(head) > 4096) return;
	int cfg = fdt_path_offset(head, "/configurations/config-1");
	if (cfg >= 0) {
		int len = 0;
		const char *p = fdt_getprop(head, cfg, "description", &len);
		if (p && len > 0) {
			size_t c = (size_t)(len - 1);
			if (c >= dcap) c = dcap - 1;
			memcpy(desc, p, c);
			desc[c] = 0;
		}
	}
	int root = fdt_path_offset(head, "/images/rootfs-1");
	if (root >= 0) {
		int len = 0;
		const fdt32_t *sz = fdt_getprop(head, root, "data-size", &len);
		if (sz && len == 4) *rootfs_sz_out = fdt32_to_cpu(*sz);
	}
	int kern = fdt_path_offset(head, "/images/kernel-1");
	if (kern >= 0) {
		int len = 0;
		const fdt32_t *ts = fdt_getprop(head, kern, "timestamp", &len);
		if (ts && len == 4) *ts_out = fdt32_to_cpu(*ts);
	}
}

static bool read_file_str(const char *path, char *buf, size_t cap)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return false;
	ssize_t n = read(fd, buf, cap - 1);
	close(fd);
	if (n <= 0) return false;
	buf[n] = 0;
	return true;
}

static int cmd_status(void)
{
	char running = read_dt_slot();
	char ticket[33] = {0};
	bool boot_trial = read_cmdline_ticket(ticket);
	bool mounts_ok = running && !ab_live(running, boot_trial ? ticket : NULL);

	struct raw_env raw[2];
	struct record pair[2];
	bool env_ok = false, env_agreed = false;
	int env_sel = -1;
	long long fa_sz = 0, fb_sz = 0;
	bool fa_bad = true, fb_bad = true, fa_upd = false, fb_upd = false;
	char fa_desc[96] = {0}, fb_desc[96] = {0};
	uint32_t fa_ts = 0, fb_ts = 0, fa_rsz = 0, fb_rsz = 0;
	int serials[2] = {-1, -1};

	if (!media_open_ro()) {
		if (!media_read(PRIMARY, raw, ENV_BYTES) &&
		    !media_read(SECONDARY, raw + 1, ENV_BYTES)) {
			serials[0] = raw[0].serial;
			serials[1] = raw[1].serial;
			env_sel = env_pair(raw, pair);
			if (env_sel >= 0) {
				env_ok = true;
				env_agreed = pair[0].stable == pair[1].stable &&
					     pair[0].pending == pair[1].pending &&
					     pair[0].tries == pair[1].tries &&
					     !memcmp(pair[0].ticket, pair[1].ticket, 33) &&
					     !memcmp(pair[0].sha, pair[1].sha, 32);
			}
		}
		media_fit_info('a', &fa_sz, &fa_bad, &fa_upd);
		media_fit_info('b', &fb_sz, &fb_bad, &fb_upd);
		read_fit_summary('a', fa_desc, sizeof(fa_desc), &fa_ts, &fa_rsz);
		read_fit_summary('b', fb_desc, sizeof(fb_desc), &fb_ts, &fb_rsz);
		media_unlock();
	}

	bool promoted_this_boot = boot_trial && env_ok && env_agreed &&
				  pair[0].stable == running && pair[0].pending == 0;
	bool in_trial = boot_trial && !promoted_this_boot;

	unsigned wdt_left = 0;
	unsigned mask = health_probe_now(&wdt_left, in_trial);
	struct statvfs vfs = {0};
	unsigned long long ov_free_kb = 0, ov_total_kb = 0;
	if (!statvfs("/overlay", &vfs) && vfs.f_frsize) {
		ov_free_kb = ((unsigned long long)vfs.f_bavail * vfs.f_frsize) / 1024ULL;
		ov_total_kb = ((unsigned long long)vfs.f_blocks * vfs.f_frsize) / 1024ULL;
	}

	char rel[128] = {0}, rev[128] = {0}, rel_e[160] = {0}, rev_e[160] = {0};
	read_openwrt_field("DISTRIB_RELEASE", rel, sizeof(rel));
	read_openwrt_field("DISTRIB_REVISION", rev, sizeof(rev));
	json_escape(rel, rel_e, sizeof(rel_e));
	json_escape(rev, rev_e, sizeof(rev_e));

	char env_sha[65] = {0};
	if (env_ok && pair[0].pending) hex_encode(pair[0].sha, 32, env_sha);

	char trial_state[600] = {0};
	bool has_trial_state = read_file_str("/tmp/xr-trial/state.json", trial_state,
					     sizeof(trial_state)) &&
			       json_object_safe(trial_state, strlen(trial_state));
	if (has_trial_state) {
		size_t n = strlen(trial_state);
		while (n && isspace((unsigned char)trial_state[n - 1])) trial_state[--n] = 0;
	}

	char fa_de[128] = {0}, fb_de[128] = {0};
	json_escape(fa_desc, fa_de, sizeof(fa_de));
	json_escape(fb_desc, fb_de, sizeof(fb_de));

	char meta_cur[1024] = {0};
	bool has_meta = read_file_str("/overlay/.xr_meta.json", meta_cur, sizeof(meta_cur)) &&
			json_object_safe(meta_cur, strlen(meta_cur));
	if (has_meta) {
		size_t n = strlen(meta_cur);
		while (n && isspace((unsigned char)meta_cur[n - 1])) meta_cur[--n] = 0;
	}

	printf("{\"ok\":true,\"running_slot\":\"%c\",\"in_trial\":%s,\"promoted_this_boot\":%s,\"trial_ticket\":\"%s\","
	       "\"mounts_ok\":%s,\"release\":\"%s\",\"revision\":\"%s\","
	       "\"env\":{\"valid\":%s,\"agreed\":%s,\"selected\":%d,\"serials\":[%d,%d],"
	       "\"confirmed\":\"%s\",\"pending\":\"%s\",\"tries\":\"%s\","
	       "\"ticket\":\"%s\",\"sha256\":\"%s\"},"
	       "\"overlay\":{\"free_kb\":%llu,\"total_kb\":%llu},"
	       "\"slots\":{"
	       "\"a\":{\"bytes\":%lld,\"corrupted\":%s,\"updating\":%s,\"description\":\"%s\",\"timestamp\":%u,\"rootfs_bytes\":%u},"
	       "\"b\":{\"bytes\":%lld,\"corrupted\":%s,\"updating\":%s,\"description\":\"%s\",\"timestamp\":%u,\"rootfs_bytes\":%u}},"
	       "\"health\":{\"mask\":%u,\"space\":%s,\"bridge_radios\":%s,\"npu\":%s,"
	       "\"mgmt_wired\":%s,\"ssh\":%s,\"luci\":%s,\"wdt_left\":%u,\"wdt_ok\":%s},"
	       "\"slot_meta\":%s,\"trial_state\":%s}\n",
	       running ? running : '?', in_trial ? "true" : "false",
	       promoted_this_boot ? "true" : "false", in_trial ? ticket : "",
	       mounts_ok ? "true" : "false", rel_e, rev_e,
	       env_ok ? "true" : "false", env_agreed ? "true" : "false", env_sel,
	       serials[0], serials[1],
	       (env_ok && pair[0].stable) ? (pair[0].stable == 'a' ? "a" : "b") : "",
	       (env_ok && pair[0].pending) ? (pair[0].pending == 'a' ? "a" : "b") : "",
	       (env_ok && pair[0].tries) ? (pair[0].tries == '1' ? "1" : "0") : "",
	       (env_ok && pair[0].pending) ? pair[0].ticket : "", env_sha,
	       ov_free_kb, ov_total_kb,
	       fa_sz, fa_bad ? "true" : "false", fa_upd ? "true" : "false", fa_de, fa_ts, fa_rsz,
	       fb_sz, fb_bad ? "true" : "false", fb_upd ? "true" : "false", fb_de, fb_ts, fb_rsz,
	       mask, (mask & SPACE) ? "true" : "false", (mask & BRIDGE) ? "true" : "false",
	       (mask & NPU_OK) ? "true" : "false", (mask & MANAGEMENT) ? "true" : "false",
	       (mask & SSH_OK) ? "true" : "false", (mask & LUCI) ? "true" : "false",
	       wdt_left, wdt_left >= 12 && wdt_left <= 24 ? "true" : "false",
	       has_meta ? meta_cur : "null",
	       has_trial_state ? trial_state : "null");
	return 0;
}

static int json_err(const char *msg)
{
	char esc[384] = {0};
	json_escape(msg, esc, sizeof(esc));
	printf("{\"ok\":false,\"error\":\"%s\"}\n", esc);
	return 1;
}

static int cmd_clear(void)
{
	char running = read_dt_slot();
	char ticket[33];
	if (!running || read_cmdline_ticket(ticket))
		return json_err("cannot clear while in trial or invalid slot");
	struct session s = {.mounts = {running, running, running, true},
			    .authorize = ok_authorize, .overlay_ok = inactive_overlay_ok};
	if (ab_begin(&s)) return json_err("failed to lock A/B storage");
	int rc = ab_clear();
	ab_end();
	if (rc) return json_err("no clearable failed trial state (or env mismatch)");
	printf("{\"ok\":true,\"action\":\"clear\",\"confirmed\":\"%c\"}\n", running);
	return 0;
}

static int compute_sha256(const unsigned char *buf, size_t len, uint8_t out[32])
{
	unsigned olen = 0;
	return EVP_Digest(buf, len, out, &olen, EVP_sha256(), NULL) == 1 && olen == 32 ? 0 : -1;
}

static int cmd_verify(const char *bundle_path)
{
	char running = read_dt_slot();
	if (!running) return json_err("cannot determine running slot");
	char target = running == 'a' ? 'b' : 'a';
	struct bundle b;
	char err[256] = {0};
	if (load_bundle_tar(bundle_path, target, &b, err, sizeof(err)))
		return json_err(err);
	struct image img = {.slot = target, .bytes = (uint32_t)b.fit_len};
	if (compute_sha256(b.fit, b.fit_len, img.sha)) {
		bundle_free(&b);
		return json_err("sha256 failed");
	}
	if (media_authorize(&b.permit, &img, b.fit, b.fit_len)) {
		bundle_free(&b);
		return json_err("Ed25519 signature or FIT/DTB verification failed");
	}
	char sha_hex[65];
	hex_encode(img.sha, 32, sha_hex);
	printf("{\"ok\":true,\"action\":\"verify\",\"running_slot\":\"%c\","
	       "\"target_slot\":\"%c\",\"bytes\":%zu,\"sha256\":\"%s\",\"manifest\":%s}\n",
	       running, target, b.fit_len, sha_hex, b.has_manifest ? b.manifest : "null");
	bundle_free(&b);
	return 0;
}

static int gen_ticket(char out[33])
{
	uint8_t raw[16];
	if (RAND_bytes(raw, sizeof(raw)) != 1) return -1;
	hex_encode(raw, sizeof(raw), out);
	return 0;
}

static int cmd_stage(const char *bundle_path, const char *mode, bool keep_config)
{
	if (strcmp(mode, "auto") && strcmp(mode, "trial") && strcmp(mode, "witness"))
		return json_err("invalid mode (must be auto, trial, or witness)");
	char running = read_dt_slot();
	char active_ticket[33];
	if (!running || read_cmdline_ticket(active_ticket))
		return json_err("this boot started in trial mode; reboot once into the confirmed slot before staging another upgrade");
	if (ab_live(running, NULL))
		return json_err("live root/overlay mount verification failed");
	char target = running == 'a' ? 'b' : 'a';

	struct bundle b;
	char err[256] = {0};
	if (load_bundle_tar(bundle_path, target, &b, err, sizeof(err)))
		return json_err(err);
	struct image img = {.slot = target, .bytes = (uint32_t)b.fit_len};
	if (compute_sha256(b.fit, b.fit_len, img.sha) || gen_ticket(img.ticket)) {
		bundle_free(&b);
		return json_err("crypto initialization failed");
	}
	if (media_authorize(&b.permit, &img, b.fit, b.fit_len)) {
		bundle_free(&b);
		return json_err("Ed25519 signature or FIT/DTB verification failed");
	}

	/* Auto-clear leftover consumed failed trial (tries=0) if present. */
	struct session s = {.mounts = {running, running, running, true},
			    .source = b.fit, .length = (uint32_t)b.fit_len,
			    .authorize = ok_authorize, .overlay_ok = inactive_overlay_ok,
			    .permit = &b.permit};
	if (ab_begin(&s)) {
		bundle_free(&b);
		return json_err("failed to lock A/B storage");
	}
	struct raw_env raw[2];
	struct record pair[2];
	bool need_clear = false;
	if (!media_read(PRIMARY, raw, ENV_BYTES) && !media_read(SECONDARY, raw + 1, ENV_BYTES) &&
	    env_pair(raw, pair) >= 0 &&
	    pair[0].stable == running && pair[1].stable == running &&
	    pair[0].pending == target && pair[1].pending == target &&
	    pair[0].tries == '0' && pair[1].tries == '0') {
		need_clear = true;
	}
	if (need_clear) {
		if (ab_clear()) {
			ab_end();
			bundle_free(&b);
			return json_err("failed to clear previous failed trial state");
		}
		ab_end();
		if (ab_begin(&s)) {
			bundle_free(&b);
			return json_err("failed to re-lock A/B storage after clear");
		}
	}

	if (stage_inactive_overlay(target, true, keep_config, mode, img.ticket,
				   b.has_manifest ? b.manifest : NULL, err, sizeof(err))) {
		ab_end();
		bundle_free(&b);
		return json_err(err);
	}
	int rc = ab_stage(&img);
	ab_end();
	if (rc) {
		bundle_free(&b);
		return json_err("ab_stage failed (UBI write, readback, or env arm failed)");
	}
	char sha_hex[65];
	hex_encode(img.sha, 32, sha_hex);
	printf("{\"ok\":true,\"action\":\"stage\",\"running_slot\":\"%c\",\"target_slot\":\"%c\","
	       "\"mode\":\"%s\",\"keep_config\":%s,\"bytes\":%zu,\"ticket\":\"%s\",\"sha256\":\"%s\"}\n",
	       running, target, mode, keep_config ? "true" : "false", b.fit_len, img.ticket, sha_hex);
	bundle_free(&b);
	return 0;
}

static int cmd_switch(const char *mode)
{
	if (strcmp(mode, "auto") && strcmp(mode, "trial") && strcmp(mode, "witness"))
		return json_err("invalid mode");
	char running = read_dt_slot();
	char active_ticket[33];
	if (!running || read_cmdline_ticket(active_ticket))
		return json_err("this boot started in trial mode; reboot once into the confirmed slot before switching slots");
	if (ab_live(running, NULL))
		return json_err("live mounts invalid");
	char target = running == 'a' ? 'b' : 'a';

	/* Auto-clear consumed failed trial first if needed. */
	struct session s = {.mounts = {running, running, running, true},
			    .authorize = ok_authorize, .overlay_ok = inactive_overlay_ok};
	if (ab_begin(&s)) return json_err("failed to lock storage");
	struct raw_env raw[2];
	struct record pair[2];
	int sel = (!media_read(PRIMARY, raw, ENV_BYTES) && !media_read(SECONDARY, raw + 1, ENV_BYTES))
		? env_pair(raw, pair) : -1;
	if (sel < 0) {
		ab_end();
		return json_err("invalid ubootenv pair");
	}
	if (pair[0].stable == running && pair[1].stable == running &&
	    pair[0].pending == target && pair[1].pending == target &&
	    pair[0].tries == '0' && pair[1].tries == '0') {
		if (ab_clear()) {
			ab_end();
			return json_err("failed to clear previous failed trial");
		}
		ab_end();
		if (ab_begin(&s)) return json_err("failed to re-lock storage");
		sel = (!media_read(PRIMARY, raw, ENV_BYTES) && !media_read(SECONDARY, raw + 1, ENV_BYTES))
			? env_pair(raw, pair) : -1;
	}
	if (sel < 0 || pair[0].stable != running || pair[1].stable != running ||
	    pair[0].pending || pair[1].pending) {
		ab_end();
		return json_err("env not in clean confirmed state");
	}

	struct image img = {.slot = target};
	if (media_fit_size(&img)) {
		ab_end();
		return json_err("inactive FIT volume missing or invalid");
	}
	unsigned char *buf = malloc(img.bytes);
	if (!buf) {
		ab_end();
		return json_err("out of memory reading inactive FIT");
	}
	enum volume fvol = target == 'a' ? FIT_A : FIT_B;
	if (media_read(fvol, buf, img.bytes) || ab_check_fit(buf, img.bytes, target) ||
	    compute_sha256(buf, img.bytes, img.sha) || gen_ticket(img.ticket)) {
		free(buf);
		ab_end();
		return json_err("inactive FIT failed integrity or DTB slot binding check");
	}
	free(buf);

	char err[256] = {0};
	if (stage_inactive_overlay(target, false, false, mode, img.ticket, NULL, err, sizeof(err))) {
		ab_end();
		return json_err(err);
	}

	struct record next = {.stable = running, .pending = target, .tries = '1'};
	memcpy(next.ticket, img.ticket, 33);
	memcpy(next.sha, img.sha, 32);
	struct raw_env out, check;
	enum volume dest = sel ? PRIMARY : SECONDARY;
	if (env_next(raw + sel, &next, &out) ||
	    media_write(dest, &out, sizeof(out)) ||
	    media_read(dest, &check, sizeof(check)) ||
	    memcmp(&out, &check, sizeof(out))) {
		ab_end();
		return json_err("failed to arm switch trial in ubootenv");
	}
	ab_end();
	char sha_hex[65];
	hex_encode(img.sha, 32, sha_hex);
	printf("{\"ok\":true,\"action\":\"switch\",\"running_slot\":\"%c\",\"target_slot\":\"%c\","
	       "\"mode\":\"%s\",\"ticket\":\"%s\",\"sha256\":\"%s\"}\n",
	       running, target, mode, img.ticket, sha_hex);
	return 0;
}

static int cmd_confirm(void)
{
	char running = read_dt_slot();
	char ticket[33];
	if (!running || !read_cmdline_ticket(ticket) || ab_live(running, ticket))
		return json_err("not currently running a valid trial boot");
	int dirfd = open("/tmp/xr-trial", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (dirfd < 0) return json_err("xr-trial mailbox not active");
	char payload[40];
	snprintf(payload, sizeof(payload), "%s\n", ticket);
	if (write_file_atomic(dirfd, "confirm", payload, strlen(payload), 0600)) {
		close(dirfd);
		return json_err("failed to write confirm signal");
	}
	close(dirfd);

	/* Poll up to 4 seconds for immediate promotion. */
	for (int i = 0; i < 8; i++) {
		usleep(500000);
		if (!media_lock()) {
			struct raw_env raw[2];
			struct record pair[2];
			bool done = !media_read(PRIMARY, raw, ENV_BYTES) &&
				    !media_read(SECONDARY, raw + 1, ENV_BYTES) &&
				    env_pair(raw, pair) >= 0 &&
				    pair[0].stable == running && pair[1].stable == running &&
				    !pair[0].pending && !pair[1].pending;
			media_unlock();
			if (done) {
				printf("{\"ok\":true,\"action\":\"confirm\",\"confirmed\":true,\"slot\":\"%c\"}\n",
				       running);
				return 0;
			}
		}
	}
	printf("{\"ok\":true,\"action\":\"confirm\",\"confirmed\":false,\"queued\":true,\"slot\":\"%c\"}\n",
	       running);
	return 0;
}

static int cmd_rollback(void)
{
	char running = read_dt_slot();
	char ticket[33];
	if (!running || !read_cmdline_ticket(ticket) || ab_live(running, ticket))
		return json_err("not currently running a valid trial boot");
	int dirfd = open("/tmp/xr-trial", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (dirfd < 0) return json_err("xr-trial mailbox not active");
	char payload[40];
	snprintf(payload, sizeof(payload), "%s\n", ticket);
	if (write_file_atomic(dirfd, "rollback", payload, strlen(payload), 0600)) {
		close(dirfd);
		return json_err("failed to write rollback signal");
	}
	close(dirfd);
	printf("{\"ok\":true,\"action\":\"rollback\",\"slot\":\"%c\"}\n", running);
	return 0;
}

static int cmd_reboot(void)
{
	printf("{\"ok\":true,\"action\":\"reboot\"}\n");
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, 0);
			dup2(devnull, 1);
			dup2(devnull, 2);
			if (devnull > 2) close(devnull);
		}
		sleep(1);
		sync();
		execl("/sbin/reboot", "reboot", (char *)NULL);
		_exit(1);
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) return json_err("usage: xr-ab status|clear|verify|stage|switch|confirm|rollback|reboot");
	const char *cmd = argv[1];
	if (!strcmp(cmd, "status")) return cmd_status();
	if (!strcmp(cmd, "clear")) return cmd_clear();
	if (!strcmp(cmd, "confirm")) return cmd_confirm();
	if (!strcmp(cmd, "rollback")) return cmd_rollback();
	if (!strcmp(cmd, "reboot")) return cmd_reboot();
	if (!strcmp(cmd, "verify")) {
		if (argc < 3) return json_err("verify requires bundle path");
		return cmd_verify(argv[2]);
	}
	if (!strcmp(cmd, "stage")) {
		if (argc < 3) return json_err("stage requires bundle path");
		const char *mode = "auto";
		bool keep = true;
		for (int i = 3; i < argc; i++) {
			if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = argv[++i];
			else if (!strcmp(argv[i], "--keep-config") && i + 1 < argc)
				keep = strcmp(argv[++i], "0") != 0;
			else return json_err("unknown stage option");
		}
		return cmd_stage(argv[2], mode, keep);
	}
	if (!strcmp(cmd, "switch")) {
		const char *mode = "auto";
		for (int i = 2; i < argc; i++) {
			if (!strcmp(argv[i], "--mode") && i + 1 < argc) mode = argv[++i];
			else return json_err("unknown switch option");
		}
		return cmd_switch(mode);
	}
	return json_err("unknown command");
}
#endif
