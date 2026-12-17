# Build only in a new NAS scratch directory. No flash or deployment target.
SHELL := /bin/bash
.SHELLFLAGS := -eu -o pipefail -c
SRC := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
export SOURCE_DATE_EPOCH := 1797298560
BASE_SHA := f1dd7b6290a49e143084eb2a30d6174c80a688198c1c75660017b2d529769aa0
ITS = bash "$(S)/scripts/mkits.sh" -A arm64 -C gzip -a 0x80200000 -e 0x80200000 -v 6.18.60 -k kernel-1 -c config-1 -H sha256
.PHONY: all
all: rescue.fit.lab A.fit.lab B.fit.lab

base.ok:
	test -f "$(F)" && test -x "$(L)/usr/gen_init_cpio"
	echo "$(BASE_SHA)  $(F)" | sha256sum -c -
	for p in kernel-1 rootfs-1 fdt-1; do dd if="$(F)" of="$$p" bs=1M iflag=skip_bytes,count_bytes skip=$$(fdtget -tu "$(F)" /images/$$p data-position) count=$$(fdtget -tu "$(F)" /images/$$p data-size) status=none; done
	unsquashfs4 -processors 2 -no-progress -d root -excludes rootfs-1 dev/console
	test "$$(fdtget fdt-1 / model)" = "Gemtek XR1710G"
	touch $@

rescue.fit.lab: base.ok $(SRC)rescue.cpio.list $(SRC)rescue.init
	cp "$(SRC)rescue.init" rescue.init
	"$(L)/usr/gen_init_cpio" -t $(SOURCE_DATE_EPOCH) -o rescue.cpio "$(SRC)rescue.cpio.list"
	cp fdt-1 rescue.dtb
	fdtput -d rescue.dtb /chosen rootdisk bootargs-append
	fdtput -t s rescue.dtb /chosen bootargs "console=ttyS0,115200 earlycon rdinit=/init"
	for dev in spi@1fa10000 pcie@1fc00000 pcie@1fc20000 pcie@1fc40000 npu@1e900000 ethernet@1fb50000/ethernet@2 ethernet@1fb50000/ethernet@4 switch@1fb58000/ports/port@2; do fdtput -t s rescue.dtb /soc/$$dev status disabled; done
	fdtput -d rescue.dtb /soc/ethernet@1fb50000 airoha,npu
	for dev in ethernet@1fb50000/ethernet@1 switch@1fb58000/ports/port@1; do fdtput -d rescue.dtb /soc/$$dev nvmem-cells nvmem-cell-names; done
	$(ITS) -D XR1710G-RAM-DIAG -i rescue.cpio -d rescue.dtb -o rescue.its
	sed -i '/type = "ramdisk";/a\			compression = "none";' rescue.its
	mkimage -f rescue.its $@
	test "$$(stat -c %s $@)" -le 33554432


# T5 must be built in a fresh directory. R and both system FITs use the same Image.
ifeq ($(T5),1)
.PHONY: t5-kernel
t5-kernel: base.ok
ifeq ($(PROMOTE),1)
	echo "657623283a309a8c2bd01348e5fb84ffe0038575aa79d89332fa3718b3f984dd  $(T5_IMAGE)" | sha256sum -c -
	gzip -n -9 -c "$(T5_IMAGE)" > kernel-1
else
	grep -Fxq 'CONFIG_WATCHDOG_SYSFS=y' "$(L)/.config"
	grep -Fxq 'CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y' "$(L)/.config"
	grep -Fxq 'CONFIG_AIROHA_WATCHDOG=y' "$(L)/.config"
	grep -aFq 'airoha_wdt.trial_arm' "$(L)/arch/arm64/boot/Image"
	gzip -n -9 -c "$(L)/arch/arm64/boot/Image" > kernel-1
endif
rescue.fit.lab: t5-kernel
ifeq ($(PROMOTE),1)
RUNNER := xr-promote
else
RUNNER := xr-trial
endif
system.pagesync: $(RUNNER) $(if $(filter 1,$(PROD)),xr-ab) t5-kernel
endif

system.pagesync: base.ok
	cp -a root labroot
	for p in sbin/sysupgrade sbin/firstboot sbin/factoryreset usr/sbin/fw_setenv usr/libexec/rpcd/luci.airoha_{factory,recovery}; do test -e labroot/$$p; ln -sfn /bin/false labroot/$$p; done
	unsquashfs4 -processors 2 -no-progress -pf original.pf rootfs-1
	LC_ALL=C sed -E '1,/^#$$/s@^(sbin/(sysupgrade|firstboot|factoryreset)|usr/sbin/fw_setenv|usr/libexec/rpcd/luci.airoha_(factory|recovery)) [RS] ([0-9]+) .*@\1 S \4 777 0 0 /bin/false@' original.pf > lab.pf
ifeq ($(T5),1)
	test "$$(stat -c %s xr-ab.pub)" = 32
	$(OPENSSL) pkey -pubin -in xr-health.pub -outform DER | tail -c 32 > health.raw
	test "$$(stat -c %s health.raw)" = 32 && ! cmp -s xr-ab.pub health.raw
	install -m 755 $(RUNNER) labroot/usr/sbin/xr-trial
	install -m 755 "$(SRC)trial.init" labroot/etc/init.d/xr-trial
	ln -s ../init.d/xr-trial labroot/etc/rc.d/S97xr-trial
	install -m 644 xr-ab.pub xr-health.pub labroot/etc/
	for path in usr/sbin/xr-trial etc/init.d/xr-trial etc/xr-ab.pub etc/xr-health.pub; do \
	  printf '%s F %s %s 0 0 cat labroot/%s\n' "$$path" "$(SOURCE_DATE_EPOCH)" "$$(stat -c %a labroot/$$path)" "$$path"; \
	done > t5.pf
	echo "etc/rc.d/S97xr-trial S $(SOURCE_DATE_EPOCH) 777 0 0 ../init.d/xr-trial" >> t5.pf
ifeq ($(PROD),1)
	install -m 755 xr-ab labroot/usr/sbin/xr-ab
	install -m 755 "$(SRC)luci/luci.xr_ab" labroot/usr/libexec/rpcd/luci.xr_ab
	install -m 644 "$(SRC)luci/luci-app-xr-ab.menu.json" labroot/usr/share/luci/menu.d/luci-app-xr-ab.json
	install -m 644 "$(SRC)luci/luci-app-xr-ab.acl.json" labroot/usr/share/rpcd/acl.d/luci-app-xr-ab.json
	install -d -m 755 labroot/www/luci-static/resources/view/xr_ab
	install -m 644 "$(SRC)luci/upgrade.js" labroot/www/luci-static/resources/view/xr_ab/upgrade.js
	echo "www/luci-static/resources/view/xr_ab D $(SOURCE_DATE_EPOCH) 755 0 0" >> t5.pf
	for path in usr/sbin/xr-ab usr/libexec/rpcd/luci.xr_ab usr/share/luci/menu.d/luci-app-xr-ab.json usr/share/rpcd/acl.d/luci-app-xr-ab.json www/luci-static/resources/view/xr_ab/upgrade.js; do \
	  printf '%s F %s %s 0 0 cat labroot/%s\n' "$$path" "$(SOURCE_DATE_EPOCH)" "$$(stat -c %a labroot/$$path)" "$$path"; \
	done >> t5.pf
endif
	cat t5.pf lab.pf > combined.pf
	mv combined.pf lab.pf
endif
	env -u SOURCE_DATE_EPOCH mksquashfs4 - lab.squashfs -pf lab.pf -noappend -no-progress -processors 2 -comp xz -b 262144 -no-xattrs -mkfs-time $(SOURCE_DATE_EPOCH)
	mv lab.squashfs system.sq
	dd if=system.sq of=$@ bs=4096 conv=sync status=none
	unsquashfs4 -processors 2 -no-progress -d verify -excludes system.sq dev/console
	diff -qr --no-dereference labroot verify

A.fit.lab B.fit.lab: %.fit.lab: base.ok system.pagesync
	cp fdt-1 $*.dtb
	slot=$$(echo $* | tr AB ab); \
	fdtput -t s $*.dtb /chosen xr-slot $$slot; \
	fdtput -t s $*.dtb /chosen bootargs "console=ttyS0,115200 earlycon ubi.block=0,fit_$$slot root=/dev/fit0 rootwait fstools_overlay_name=data_$$slot"; \
	vol=/soc/spi@1fa10000/nand@0/partitions/partition@700000/volumes/ubi-volume-fit; \
	id=6; if test "$$slot" = b; then id=8; fi; \
	fdtput -t s $*.dtb "$$vol" volname fit_$$slot; \
	fdtput -t u $*.dtb "$$vol" volid "$$id"
	$(ITS) -D XR1710G-LAB-$* -r system -d $*.dtb -o $*.its
	mkimage -E -B 0x1000 -p 0x1000 -f $*.its $@
	test "$$(stat -c %s $@)" -le 67108864

.PHONY: smoke
smoke: all
	python3 "$(SRC)inspect_fit.py" $(if $(filter 1,$(PROD)),--prod,$(if $(filter 1,$(T5)),--t5))
	gzip -dc kernel-1 > Image
	(sleep 8; echo "pmemsave 0x40000000 0x10000000 ram.dump"; echo quit) | timeout 22 /usr/bin/qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a53 -m 256M -nodefaults -nographic -nic none -monitor stdio -kernel Image -initrd rescue.cpio -append "console=ttyS0,115200 earlycon ubi.block=0,fit root=/dev/fit0 rootwait" >qemu.log 2>&1
	LC_ALL=C strings ram.dump | grep -E '^XR-RAM-PID1-READY$$|^XR-IP-OK$$|^Kernel command line: console|^Freeing initrd memory:|^Warning: unable to open an initial console|^Run /init as init process' > smoke.log
	grep -Fx XR-RAM-PID1-READY smoke.log
	grep -Fx XR-IP-OK smoke.log


UB_SHA := 4f42ab796f4a3715328474a97189cd153a4a0f07dd0f15185ea424b8256be53f
export KBUILD_BUILD_USER := xr
export KBUILD_BUILD_HOST := lab
.PHONY: boot-test serial-test
boot-test:
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror "$(SRC)test_boot.c" -o boot-test.bin
	./boot-test.bin
serial-test:
	python3 -B "$(SRC)test_serial.py"

u-boot.img.lab: $(SRC)xrboot.c $(SRC)lab-factory.patch $(SRC)Makefile $(SRC)10g.patch $(SRC)qdma-rx.patch $(SRC)http-last-header.patch
	echo "$(UB_SHA)  $(UB_TAR)" | sha256sum -c -
	mkdir upstream
	tar xzf "$(UB_TAR)" -C upstream --strip-components=1
	cp "$(SRC)xrboot.c" upstream/board/airoha/an7581/
	patch -d upstream -p1 < "$(SRC)lab-factory.patch"
	patch -d upstream -p1 --fuzz=0 < "$(SRC)10g.patch"
	patch -d upstream -p1 --fuzz=0 < "$(SRC)qdma-rx.patch"
	patch -d upstream -p1 --fuzz=0 < "$(SRC)http-last-header.patch"
	echo 'obj-y += xrboot.o' >> upstream/board/airoha/an7581/Makefile
	$(MAKE) -C upstream xr1710g_defconfig
	grep -qx CONFIG_ENV_REDUNDANT=y upstream/.config
	grep -qx CONFIG_ENV_IS_IN_UBI=y upstream/.config
	grep -qx '# CONFIG_ENV_UBI_VOLUME_CREATE is not set' upstream/.config
	$(MAKE) -C upstream -j5
	grep -w do_xrboot upstream/u-boot.sym
	test "$$(stat -c %s upstream/u-boot.img)" -le 1048576
	cp upstream/u-boot.img $@

# RAM test only. Reuse the verified XR1710G control DT and shim, no slot prefix.
xr10g-ram.fit.lab: u-boot.img.lab
	echo "44e8911c55d3e8f2a8be1befb8a8d892047780ab46850057949a661ec2e45953  $(SLOT)" | sha256sum -c -
	tail -c +8449 "$(SLOT)" > original.fit
	dumpimage -T flat_dt -p 0 -o control.dtb original.fit
	dumpimage -T flat_dt -p 1 -o shim.bin original.fit
	test "$$(fdtget -tx control.dtb / fit-base)" = 81800000
	dtc -I dtb -O dts original.fit | awk '/^[[:space:]]*(timestamp|value) =/{next} /^[[:space:]]*data =/{n++; print "data = /incbin/(\"" (n==1?"control.dtb":n==2?"shim.bin":"upstream/u-boot.bin") "\");"; next} {print} END{if(n!=3) exit 1}' > lab.its
	mkimage -f lab.its $@
	test "$$(stat -c %s $@)" -le 1040128
	n=0; for p in control.dtb shim.bin upstream/u-boot.bin; do dumpimage -T flat_dt -p $$n -o readback.bin $@; cmp readback.bin $$p; n=$$((n+1)); done
	grep -w airoha_recovery_poll_link upstream/u-boot.sym

.PHONY: test-10g
test-10g: u-boot.img.lab
	sed -n '/^#define AIROHA_RECOVERY_LINK_POLL_MS/p; /^static void airoha_gdm4_recovery_prime(struct airoha_eth \*eth)$$/,/^}/p; /^void airoha_recovery_poll_link(struct udevice \*dev)$$/,/^}/p' upstream/drivers/net/airoha_eth.c > driver_parts.h
	$(CC) -I. -std=c11 -Wall -Wextra -Werror "$(SRC)test_10g.c" -o test-10g.bin
	./test-10g.bin

.PHONY: test-qdma
test-qdma: u-boot.img.lab
	sed -n '/^#define QDMA_DESC_.*_MASK /p; /^static int airoha_eth_recv_qdma(/,/^}/ { /desc = &q->desc\[q->head\];/,/msg1 = le32_to_cpu(desc->msg1);/ { /msg1 = le32_to_cpu(desc->msg1);/!p; }; }' upstream/drivers/net/airoha_eth.c > rx_path.h
	$(CC) -I. -std=c11 -Wall -Wextra -Werror "$(SRC)test_qdma.c" -o test-qdma.bin
	./test-qdma.bin

.PHONY: parser-test
parser-test: u-boot.img.lab
	for variant in baseline fixed; do \
	  cp upstream/lib/lwip/lwip/src/apps/http/httpd.c httpd-test.c; \
	  flags=""; if test "$$variant" = baseline; then patch -R --fuzz=0 httpd-test.c < "$(SRC)http-last-header.patch"; flags=-DBASELINE; fi; \
	  awk '/^lwip_strni*str\(/ {print "static char *"; fn=1} fn {print} /^}/ {fn=0}' upstream/lib/lwip/lwip/src/core/def.c > http_parser.h; \
	  echo 'static err_t' >> http_parser.h; sed -n '/^http_post_request(/,/^}/p' httpd-test.c >> http_parser.h; \
	  $(CC) -I. -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-variable $$flags "$(SRC)test_http.c" -o parser-test.bin; \
	  ./parser-test.bin; \
	done

# Run in a new, empty build directory. Only pinned lab images are accepted.
.PHONY: transaction-test
transaction-test:
	test ! -e ab-test
	mkdir ab-test
	cd ab-test && cp "$(LAB)/A.fit.lab" "$(LAB)/B.fit.lab" . && grep -E '  [AB]\.fit\.lab$$' "$(SRC)../checks/SHA256SUMS" | sha256sum -c -
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror $(CFLAGS) "$(SRC)transaction.c" "$(SRC)test_transaction.c" -lcrypto -o ab-test/check
	cd ab-test && ./check

.PHONY: env-test
env-test: u-boot.img.lab
	grep -qx CONFIG_ENV_SIZE=0x4000 upstream/.config
	grep -qx '# CONFIG_ENV_REDUNDANT_UPGRADE is not set' upstream/.config
	sed -n '/^#define ENV_SINGLE_HEADER_SIZE/,/^int env_import_redund(/{ /^int env_import_redund(/!p; }' upstream/env/common.c > selector.h
	$(CC) -I. -std=c11 -Wall -Wextra -Werror "$(SRC)test_env.c" -lz -o env-test.bin
	./env-test.bin

.PHONY: store-test
store-test: transaction-test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror $(CFLAGS) $(addprefix $(SRC),transaction.c ab_env.c ab_store.c test_store.c) -lcrypto -lz -o ab-test/check-store
	cd ab-test && ./check-store

# Native ARM64 lab host with the OpenWrt musl toolchain and target staging.
.PHONY: ubi-test
ubi-test: store-test admit-test
	test -f "$(TARGET)/usr/lib/libubi-utils.a"
	$(TARGET_CC) -static -std=gnu11 -Os -Wall -Wextra -Werror -I"$(TARGET)/usr/include" -I"$(DTC_LIB)" $(ADMIT) $(addprefix $(SRC),transaction.c ab_env.c ab_store.c ab_health.c ab_live.c test_ubi.c) -L"$(TARGET)/usr/lib" -lubi-utils -lcrypto -lz -pthread -o ab-test/check-ubi
	./ab-test/check-ubi
	$(TARGET_CC) -static -std=gnu11 -Os -Wall -Wextra -Werror -I"$(TARGET)/usr/include" -I"$(DTC_LIB)" $(ADMIT) "$(SRC)test_admit.c" -L"$(TARGET)/usr/lib" -lcrypto -pthread -o ab-test/check-admit-musl
	cd ab-test && ./check-admit-musl
	$(TARGET_CC) -static -std=gnu11 -Os -Wall -Wextra -Werror -I"$(TARGET)/usr/include" $(addprefix $(SRC),transaction.c ab_env.c ab_store.c test_store.c) -L"$(TARGET)/usr/lib" -lcrypto -lz -pthread -o ab-test/check-musl
	cd ab-test && ./check-musl

# Use the staging tree's upstream dtc sources, never host .o files.
DTC_LIB ?= $(STAGING_DIR)/../build_dir/host/u-boot-v2026.10/scripts/dtc/libfdt
ADMIT = $(addprefix $(SRC),ab_admit.c ab_config.c) $(addprefix $(DTC_LIB)/,fdt.c fdt_ro.c fdt_check.c)
.PHONY: admit-test
admit-test: transaction-test
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Werror $(CFLAGS) -I"$(DTC_LIB)" $(ADMIT) "$(SRC)test_admit.c" -lcrypto -o ab-test/check-admit
	cd ab-test && ./check-admit

# Requires a private source fixture and a fresh scratch directory.
.PHONY: config-test
config-test:
	test -d fixture/etc && test ! -e upper
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Werror $(CFLAGS) -DXR_CONFIG_TEST "$(SRC)ab_config.c" "$(SRC)test_config.c" -o check-config
	./check-config

# Lab-only paired bundle. Use a disposable Ed25519 test key, never a device key.
OPENSSL ?= /usr/bin/openssl
.PHONY: pair-lab
pair-lab: admit-test
	test -f "$(LAB_KEY)" && test ! -e lab-pair
	mkdir lab-pair
	$(OPENSSL) pkey -in "$(LAB_KEY)" -pubout -out lab-pair/test.pem
	for slot in a b; do \
	  file="ab-test/$$(echo $$slot | tr ab AB).fit.lab"; \
	  cp "$$file" "lab-pair/fit_$$slot"; \
	  { printf 'gemtek,xr1710g\nab1\nxr-ab-t1\nconfig-v1\n%s\n%s\n' "$$slot" "$$(stat -c %s "$$file")"; $(OPENSSL) dgst -sha256 -binary "$$file"; } > "manifest-$$slot"; \
	  $(OPENSSL) pkeyutl -sign -rawin -inkey "$(LAB_KEY)" -in "manifest-$$slot" -out "lab-pair/fit_$$slot.sig"; \
	  $(OPENSSL) pkeyutl -verify -rawin -pubin -inkey lab-pair/test.pem -in "manifest-$$slot" -sigfile "lab-pair/fit_$$slot.sig"; \
	done
	cd lab-pair && ../ab-test/check-admit test.pem
	tar --sort=name --mtime="@$(SOURCE_DATE_EPOCH)" --owner=0 --group=0 -cf ab-t3.tar.lab -C lab-pair fit_a fit_a.sig fit_b fit_b.sig

# Explicit profile and separate output to prevent accidental object reuse.
xr-promote: PROFILE=-DXR_PROMOTE
xr-trial: PROFILE=-DXR_TRIAL_ONLY
xr-trial xr-promote: $(addprefix $(SRC),ab_trial.c ab_health.c ab_ubi.c ab_live.c ab_store.c ab_env.c transaction.c ab_admit.c ab_config.c)
	$(TARGET_CC) -static -s -std=gnu11 -Os -Wall -Wextra -Werror $(PROFILE) -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$(TARGET)/usr/include" -I"$(DTC_LIB)" $(ADMIT) $(addprefix $(SRC),transaction.c ab_env.c ab_store.c ab_live.c ab_health.c ab_ubi.c ab_trial.c) -L"$(TARGET)/usr/lib" -lubi-utils -lcrypto -lz -pthread -o $@

xr-ab: $(addprefix $(SRC),ab_cli.c ab_health.c ab_ubi.c ab_live.c ab_store.c ab_env.c transaction.c ab_admit.c ab_config.c)
	$(TARGET_CC) -static -s -std=gnu11 -Os -Wall -Wextra -Werror -DXR_AB_CLI -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$(TARGET)/usr/include" -I"$(DTC_LIB)" $(ADMIT) $(addprefix $(SRC),transaction.c ab_env.c ab_store.c ab_live.c ab_health.c ab_ubi.c ab_cli.c) -L"$(TARGET)/usr/lib" -lubi-utils -lcrypto -lz -pthread -o $@

.PHONY: cli-test
cli-test:
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Werror $(CFLAGS) -I"$(DTC_LIB)" $(addprefix $(SRC),transaction.c ab_env.c ab_store.c test_cli.c) -lcrypto -lz -o check-cli-host
	./check-cli-host
	$(TARGET_CC) -static -std=gnu11 -Os -Wall -Wextra -Werror -I"$(TARGET)/usr/include" -I"$(DTC_LIB)" $(addprefix $(SRC),transaction.c ab_env.c ab_store.c test_cli.c) -L"$(TARGET)/usr/lib" -lcrypto -lz -pthread -o check-cli-musl
	./check-cli-musl

.PHONY: ab-bundle
ab-bundle: t5-check cli-test
	test "$(PROD)" = 1 && test "$(PROMOTE)" = 1
	rel=$$(sed -nE "s/^DISTRIB_RELEASE='([^']+)'/\1/p" verify/etc/openwrt_release); \
	rev=$$(sed -nE "s/^DISTRIB_REVISION='([^']+)'/\1/p" verify/etc/openwrt_release); \
	printf '{"board":"gemtek,xr1710g","layout":"ab1","version":"%s","revision":"%s","build":"ab-prod-v1"}\n' "$$rel" "$$rev" > bundle/manifest.json
	tar --format=ustar --sort=name --mtime="@$(SOURCE_DATE_EPOCH)" --owner=0 --group=0 --mode=0644 -cf xr1710g-ab1.tar -C bundle manifest.json fit_a fit_a.sig fit_b fit_b.sig
	sha256sum xr1710g-ab1.tar bundle/fit_a bundle/fit_a.sig bundle/fit_b bundle/fit_b.sig bundle/manifest.json > ab-bundle.sha256

# Lab-only signing, including the actual T5 FITs, never the T1 fixtures.
.PHONY: t5-check
t5-check: smoke
	test "$(T5)" = 1 && test -f "$(LAB_KEY)"
	test ! -e bundle
	mkdir bundle
	$(OPENSSL) pkey -in "$(LAB_KEY)" -pubout -out bundle/test.pem
	$(OPENSSL) pkey -in "$(LAB_KEY)" -pubout -outform DER | tail -c 32 | cmp - verify/etc/xr-ab.pub
	$(OPENSSL) pkey -pubin -in verify/etc/xr-health.pub -outform DER | wc -c | grep -x 44
	for slot in a b; do \
	  file="$$(echo $$slot | tr ab AB).fit.lab"; \
	  cp "$$file" "bundle/fit_$$slot"; \
	  { printf 'gemtek,xr1710g\nab1\nxr-ab-t1\nconfig-v1\n%s\n%s\n' "$$slot" "$$(stat -c %s "$$file")"; $(OPENSSL) dgst -sha256 -binary "$$file"; } > "manifest-$$slot"; \
	  $(OPENSSL) pkeyutl -sign -rawin -inkey "$(LAB_KEY)" -in "manifest-$$slot" -out "bundle/fit_$$slot.sig"; \
	done
	cp rescue.fit.lab bundle/fit
	$(TARGET_CC) -static -std=gnu11 -Os -Wall -Wextra -Werror -I"$(TARGET)/usr/include" -I"$(DTC_LIB)" $(ADMIT) "$(SRC)test_admit.c" -L"$(TARGET)/usr/lib" -lcrypto -pthread -o check-t5
	cd bundle && ../check-t5 test.pem
	$(TARGET_CC) -static -std=gnu11 -Os -Wall -Wextra -Werror -I"$(TARGET)/usr/include" $(addprefix $(SRC),transaction.c ab_env.c ab_store.c test_store.c) -L"$(TARGET)/usr/lib" -lcrypto -lz -pthread -o check-storage
	./check-storage

# The chainloader is the prefix-free RAM FIT only. Never include a flash image.
.PHONY: t5-bundle
t5-bundle: t5-check
	test -f "$(RAM_FIT)" && test "$$(stat -c %s "$(RAM_FIT)")" -le 1040128
	dumpimage -T flat_dt -p 2 -o t5-uboot.bin "$(RAM_FIT)"
	grep -aFq 'U-Boot 2026.07-xr-ab-t5' t5-uboot.bin
	grep -aFq 'airoha_wdt.trial_arm=1 watchdog.open_timeout=90' t5-uboot.bin
	cp "$(RAM_FIT)" bundle/uboot-ram.fit.lab
	cp "$(SRC)../checks/ab-t5.md" bundle/DO-NOT-FLASH.md
	cd bundle && sha256sum DO-NOT-FLASH.md fit fit_a fit_a.sig fit_b fit_b.sig test.pem uboot-ram.fit.lab > SHA256SUMS
	cd bundle && $(OPENSSL) pkeyutl -sign -rawin -inkey "$(LAB_KEY)" -in SHA256SUMS -out SHA256SUMS.sig
	tar --sort=name --mtime="@$(SOURCE_DATE_EPOCH)" --owner=0 --group=0 --mode=0644 -cf ab-t5.tar.lab -C bundle DO-NOT-FLASH.md fit fit_a fit_a.sig fit_b fit_b.sig test.pem uboot-ram.fit.lab SHA256SUMS SHA256SUMS.sig
	mkdir readback
	tar -xf ab-t5.tar.lab -C readback
	cd readback && cmp test.pem ../bundle/test.pem && $(OPENSSL) pkeyutl -verify -rawin -pubin -inkey test.pem -in SHA256SUMS -sigfile SHA256SUMS.sig && sha256sum -c SHA256SUMS && ../check-t5 test.pem

# Offline only. Use a new private directory with a verified archive and fixture.
.PHONY: prepare-data
prepare-data:
	test ! -e data_a && test ! -e data_b && test ! -e compact
	$(CC) -std=gnu11 -O2 -Wall -Wextra -Werror -DXR_CONFIG_TEST -DXR_PREPARE_DATA "$(SRC)ab_config.c" "$(SRC)test_config.c" -o prepare-upper
	for slot in data_a data_b; do \
	  mkdir "$$slot"; cd "$$slot"; ln -s ../fixture fixture; ../prepare-upper; unlink fixture; \
	  env -u SOURCE_DATE_EPOCH fakeroot -- sh -ec 'tar xzpf ../old/upper.tar.gz upper/etc/uci-defaults; for f in ../root/etc/uci-defaults/*; do test -c "upper/etc/uci-defaults/$${f##*/}"; done; mkfs.ubifs -U -m 2048 -e 126976 -c 793 -x none -r . -o "../$$1.ubifs"' sh "$$slot"; cd ..; \
	done
	mkdir compact
	cd compact && env -u SOURCE_DATE_EPOCH fakeroot -- sh -ec 'tar xzpf ../old/upper.tar.gz; mkdir work; ln -s 2 .fs_state; mkfs.ubifs -U -m 2048 -e 126976 -c 256 -x none -r . -o ../compact.ubifs'

# Private self-contained RAM maintenance FIT. No automatic UBI attach or write.
.PHONY: maintenance
maintenance:
	python3 -B "$(SRC)test_migration.py"
	test ! -e payload && mkdir payload
	cp lab/fit lab/fit_a lab/fit_b compact.ubifs data_a.ubifs data_b.ubifs payload/
	cd payload && sha256sum fit fit_a fit_b *.ubifs > SHA256SUMS
	dumpimage -T flat_dt -p 0 -o kernel-1 lab/fit
	dumpimage -T flat_dt -p 2 -o m1.dtb lab/fit
	cp "$(SRC)maintenance.init" rescue.init
	sed '/^dir \/www /,$$d' "$(SRC)rescue.cpio.list" > m1.list
	echo 'dir /payload 0700 0 0' >> m1.list
	for file in payload/*; do echo "file /$$file $$file 0600 0 0"; done >> m1.list
	for app in mknod umount dd head sed tar; do echo "slink /bin/$$app busybox 0777 0 0"; done >> m1.list
	for app in ubiattach ubidetach ubinfo ubimkvol ubirmvol ubirename ubiupdatevol; do echo "file /bin/$$app root/usr/sbin/$$app 0700 0 0"; done >> m1.list
	"$(L)/usr/gen_init_cpio" -t $(SOURCE_DATE_EPOCH) -o m1.cpio m1.list
	spi=/soc/spi@1fa10000; parts=$$spi/nand@0/partitions; \
	  fdtput -t s m1.dtb $$spi status okay; \
	  for part in $$(fdtget -l m1.dtb $$parts); do \
	    if test "$$part" = partition@700000; then \
	      test "$$(fdtget -tx m1.dtb $$parts/$$part reg)" = "700000 1b700000"; \
	      fdtput -d m1.dtb $$parts/$$part compatible; \
	      fdtput -t s m1.dtb $$parts/$$part label xr-maint; \
	    else fdtput m1.dtb $$parts/$$part read-only; fi; \
	  done
	fdtput -t s m1.dtb /soc/ethernet@1fb50000 status disabled
	$(ITS) -D XR1710G-M1-PRIVATE -i m1.cpio -d m1.dtb -o m1.its
	sed -i '/type = "ramdisk";/a\			compression = "none";' m1.its
	mkimage -f m1.its m1.fit.lab
	test "$$(stat -c %s m1.fit.lab)" -lt 67108864
	for i in 0 1 2; do dumpimage -T flat_dt -p $$i -o part-$$i m1.fit.lab; done
	cmp part-0 kernel-1 && cmp part-1 m1.cpio && cmp part-2 m1.dtb
	gzip -dc part-0 > Image
	(sleep 12; echo "pmemsave 0x40000000 0x10000000 m1.dump"; echo quit) | timeout 32 /usr/bin/qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a53 -m 256M -nodefaults -nographic -nic none -monitor stdio -kernel Image -initrd part-1 -append "console=ttyS0,115200 earlycon rdinit=/init" > m1.log 2>&1
	LC_ALL=C strings m1.dump | grep -Fx XR-M1-VERIFIED

# Reuse only the pinned M1 assets. Caller provides a fresh host key and
# a dedicated operator public key. There is no client private key in M2.
.PHONY: managed
managed:
	test ! -e m2.fit.lab
	echo '6315898e4d1cbf7a00b0c451fc059f4d788b0f9e6524ac3e981bd19bd6e0073e  $(M1)' | sha256sum -c -
	dumpimage -T flat_dt -p 0 -o kernel-1 "$(M1)"
	dumpimage -T flat_dt -p 2 -o m2.dtb "$(M1)"
	fe=/soc/ethernet@1fb50000; mac=$$fe/ethernet@4; \
	  test "$$(fdtget m2.dtb $$mac openwrt,netdev-name)" = lan2; \
	  test "$$(fdtget -tx m2.dtb $$mac phy-handle)" = "$$(fdtget -tx m2.dtb /soc/switch@1fb58000/mdio/ethernet-phy@5 phandle)"; \
	  test "$$(fdtget m2.dtb $$fe/ethernet@2 status)" = disabled; \
	  fdtput -t s m2.dtb $$fe status okay; fdtput -t s m2.dtb $$mac status okay; \
	  fdtput -d m2.dtb $$mac nvmem-cells nvmem-cell-names; \
	  fdtput -t bx m2.dtb $$mac local-mac-address 02 58 28 ab 17 10
	echo 'root:x:0:0:root:/root:/bin/sh' > passwd
	echo 'root:x:0:' > group
	echo /bin/sh > shells
	test "$$(wc -l < authorized_keys)" = 1 && grep -q '^ssh-ed25519 ' authorized_keys
	ssh-keygen -lf authorized_keys
	test -s host.key
	cp "$(SRC)maintenance.init" rescue.init
	sed '/^dir \/www /,$$d' "$(SRC)rescue.cpio.list" > managed.list
	cat "$(SRC)managed.cpio.list" >> managed.list
	echo 'dir /payload 0700 0 0' >> managed.list
	cd payload && sha256sum -c SHA256SUMS
	for file in payload/{fit,fit_a,fit_b,compact.ubifs,data_a.ubifs,data_b.ubifs,SHA256SUMS}; do echo "file /$$file $$file 0600 0 0"; done >> managed.list
	for app in mknod umount dd head sed tar; do echo "slink /bin/$$app busybox 0777 0 0"; done >> managed.list
	for app in ubiattach ubidetach ubinfo ubimkvol ubirmvol ubirename ubiupdatevol; do echo "file /bin/$$app root/usr/sbin/$$app 0700 0 0"; done >> managed.list
	"$(L)/usr/gen_init_cpio" -t $(SOURCE_DATE_EPOCH) -o m2.cpio managed.list
	$(ITS) -D XR1710G-M2-PRIVATE -i m2.cpio -d m2.dtb -o m2.its
	sed -i '/type = "ramdisk";/a\			compression = "none";' m2.its
	mkimage -f m2.its m2.fit.lab
	test "$$(stat -c %s m2.fit.lab)" -lt 67108864
	for i in 0 1 2; do dumpimage -T flat_dt -p $$i -o part-$$i m2.fit.lab; done
	cmp part-0 kernel-1 && cmp part-1 m2.cpio && cmp part-2 m2.dtb

# Isolated guest: test-only keys and loopback replace operator identity and LAN2.
.PHONY: managed-test
managed-test: managed
	sed -e '/^management_port() {/,/^}/c management_port() { iface=lo; }' -e '2i exec </dev/null >/dev/kmsg 2>\&1' -e 's@^# With CONFIG.*@. /check@' rescue.init > q.init
	sed -e 's/rescue.init/q.init/' -e 's/ authorized_keys 0600/ good.pub 0600/' managed.list > q.list
	echo "file /check $(SRC)test_managed.init 0755 0 0" >> q.list
	for k in good wrong; do echo "file /$$k.key $$k.key 0600 0 0" >> q.list; done
	echo 'slink /bin/dbclient dropbear 0777 0 0' >> q.list
	"$(L)/usr/gen_init_cpio" -o q.cpio q.list
	gzip -dc part-0 > Image
	(sleep 11; echo 'pmemsave 0x40000000 0x10000000 q.dump'; echo quit) | timeout 30 /usr/bin/qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a53 -m 256M -nodefaults -nographic -nic none -monitor stdio -kernel Image -initrd q.cpio -append 'console=ttyS0,115200 earlycon rdinit=/init' > q.log 2>&1
	LC_ALL=C strings q.dump | grep -E '^XR-|^test-|No auth methods could be used' > guest.log
	for marker in XR-PHY-LOADED XR-LOGIN-42 XR-DENIED-43; do grep -Fx "$$marker" guest.log; done
	grep -F 'No auth methods could be used' guest.log
	! grep -E '^test-(bad-key-accepted|login-error)' guest.log

.PHONY: receipt-test
receipt-test:
	$(TARGET_CC) -static -std=gnu11 -Os -Wall -Wextra -Werror -ffunction-sections -Wl,--gc-sections -I"$(TARGET)/usr/include" "$(SRC)test_receipt.c" -L"$(TARGET)/usr/lib" -lcrypto -pthread -o check-receipt
	/usr/bin/python3 -B "$(SRC)test_witness.py"

xr-rescue: $(addprefix $(SRC),ab_rescue.c ab_cli.c ab_admit.c ab_config.c ab_env.c)
	$(TARGET_CC) -static -s -std=gnu11 -Os -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$(TARGET)/usr/include" -I"$(DTC_LIB)" $(ADMIT) $(addprefix $(SRC),ab_env.c ab_rescue.c) -L"$(TARGET)/usr/lib" -lubi-utils -lcrypto -lz -pthread -o $@

# R1 Web Rescue FIT (uses same OpenWrt XR1710G-RAM-DIAG label for U-Boot xrboot compatibility).
# MTD0..3 (bootloader/uenv/dsd/chainloader) and reserved_bmt are strictly read-only in DT.
rescue-web.fit.lab: t5-kernel xr-rescue $(SRC)rescue.cpio.list $(SRC)rescue_web.cpio.list $(SRC)rescue_web.init $(SRC)rescue_cgi.sh $(SRC)rescue_index.html
	test "$$(stat -c %s xr-ab.pub)" = 32
	cp "$(SRC)rescue_web.init" rescue_web.init
	cp "$(SRC)rescue_cgi.sh" rescue_cgi.sh
	cp "$(SRC)rescue_index.html" rescue_index.html
	sed 's@ rescue\.init @ rescue_web.init @' "$(SRC)rescue.cpio.list" > rescue_web.list
	cat "$(SRC)rescue_web.cpio.list" >> rescue_web.list
	"$(L)/usr/gen_init_cpio" -t $(SOURCE_DATE_EPOCH) -o rescue_web.cpio rescue_web.list
	cp fdt-1 rescue_web.dtb
	fdtput -d rescue_web.dtb /chosen rootdisk bootargs-append
	fdtput -t s rescue_web.dtb /chosen bootargs "console=ttyS0,115200 earlycon rdinit=/init"
	for dev in pcie@1fc00000 pcie@1fc20000 pcie@1fc40000 npu@1e900000 ethernet@1fb50000/ethernet@2 ethernet@1fb50000/ethernet@4 switch@1fb58000/ports/port@2; do fdtput -t s rescue_web.dtb /soc/$$dev status disabled; done
	fdtput -d rescue_web.dtb /soc/ethernet@1fb50000 airoha,npu
	for dev in ethernet@1fb50000/ethernet@1 switch@1fb58000/ports/port@1; do fdtput -d rescue_web.dtb /soc/$$dev nvmem-cells nvmem-cell-names; done
	spi=/soc/spi@1fa10000; parts=$$spi/nand@0/partitions; \
	  fdtput -t s rescue_web.dtb $$spi status okay; \
	  for part in $$(fdtget -l rescue_web.dtb $$parts); do \
	    if test "$$part" = partition@700000; then \
	      test "$$(fdtget -tx rescue_web.dtb $$parts/$$part reg)" = "700000 1b700000"; \
	      fdtput -d rescue_web.dtb $$parts/$$part compatible; \
	      fdtput -t s rescue_web.dtb $$parts/$$part label xr-rescue; \
	    else fdtput rescue_web.dtb $$parts/$$part read-only; fi; \
	  done
	$(ITS) -D XR1710G-RAM-DIAG -i rescue_web.cpio -d rescue_web.dtb -o rescue_web.its
	sed -i '/type = "ramdisk";/a\			compression = "none";' rescue_web.its
	mkimage -f rescue_web.its $@
	test "$$(stat -c %s $@)" -le 33554432

.PHONY: rescue-web-test
rescue-web-test: rescue-web.fit.lab
	test "$$(fdtget rescue-web.fit.lab /configurations/config-1 description)" = "OpenWrt XR1710G-RAM-DIAG"
	test "$$(fdtget rescue_web.dtb /soc/spi@1fa10000 status)" = "okay"
	test "$$(fdtget rescue_web.dtb /soc/spi@1fa10000/nand@0/partitions/partition@700000 label)" = "xr-rescue"
	! fdtget rescue_web.dtb /soc/spi@1fa10000/nand@0/partitions/partition@700000 compatible 2>/dev/null
	for p in $$(fdtget -l rescue_web.dtb /soc/spi@1fa10000/nand@0/partitions); do \
	  if test "$$p" != "partition@700000"; then \
	    fdtget rescue_web.dtb /soc/spi@1fa10000/nand@0/partitions/$$p read-only >/dev/null; \
	  fi; \
	done
	for dev in pcie@1fc00000 pcie@1fc20000 pcie@1fc40000 npu@1e900000 ethernet@1fb50000/ethernet@2 ethernet@1fb50000/ethernet@4; do \
	  test "$$(fdtget rescue_web.dtb /soc/$$dev status)" = "disabled"; \
	done
	# QEMU loopback end-to-end test: boot kernel + rescue_web.cpio, start uhttpd on 127.0.0.1:80, verify GET /, GET /cgi-bin/rescue?action=ping, and negative POST
	printf '%s\n' \
	  '#include <arpa/inet.h>' '#include <stdio.h>' '#include <string.h>' '#include <sys/socket.h>' '#include <unistd.h>' \
	  'static int req(const char *m,const char *path,const char *want,const char *tag){int fd=socket(AF_INET,SOCK_STREAM,0);struct sockaddr_in a={.sin_family=AF_INET,.sin_port=htons(80),.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};if(fd<0||connect(fd,(void*)&a,sizeof(a)))return 1;char q[256],buf[8192];int n=snprintf(q,sizeof(q),"%s %s HTTP/1.0\r\nHost: x\r\nContent-Length: 0\r\n\r\n",m,path);if(write(fd,q,n)!=n){close(fd);return 1;}size_t t=0;ssize_t r;while(t+1<sizeof(buf)&&(r=read(fd,buf+t,sizeof(buf)-1-t))>0)t+=r;buf[t]=0;close(fd);FILE *k=fopen("/dev/kmsg","w");if(strstr(buf,want)){if(k){fprintf(k,"<5>%s-OK\n",tag);fclose(k);}return 0;}if(k){for(size_t i=0;i<t&&i<220;i++)if(buf[i]<32||buf[i]>126)buf[i]=32;fprintf(k,"<5>%s-FAIL:%.220s\n",tag,buf);fclose(k);}return 1;}' \
	  'int main(void){req("GET","/","XR1710G","XR-R1-HTTP");req("GET","/cgi-bin/rescue?action=ping","r1-web-rescue","XR-R1-CGI");req("POST","/cgi-bin/rescue?action=flash&slot=x","invalid slot","XR-R1-NEG");return 0;}' > qhttp.c
	$(TARGET_CC) -static -Os -Wall -Wextra -Werror qhttp.c -o qhttp
	sed 's@while :;@ip link set lo up; ip addr add 127.0.0.1/8 dev lo 2>/dev/null || true; /bin/uhttpd -f -S -D -N 4 -t 120 -T 60 -x /cgi-bin -h /www -p 127.0.0.1:80 </dev/null >/dev/null 2>\&1 \& sleep 2; /bin/qhttp; while :;@' rescue_web.init > qweb.init
	sed 's@ rescue_web\.init @ qweb.init @' rescue_web.list > qweb.list
	echo "file /bin/qhttp qhttp 0755 0 0" >> qweb.list
	"$(L)/usr/gen_init_cpio" -o qweb.cpio qweb.list
	gzip -dc kernel-1 > Image.r1
	(sleep 12; echo "pmemsave 0x40000000 0x10000000 r1.dump"; echo quit) | timeout 30 /usr/bin/qemu-system-aarch64 -machine virt,gic-version=3 -cpu cortex-a53 -m 256M -nodefaults -nographic -nic none -monitor stdio -kernel Image.r1 -initrd qweb.cpio -append "console=ttyS0,115200 earlycon rdinit=/init" > r1-qemu.log 2>&1
	LC_ALL=C strings r1.dump | grep -E '^XR-(IP|R1-WEB|R1-HTTP|R1-CGI|R1-NEG)-' | sort -u > r1-smoke.log
	cat r1-smoke.log
	grep -Fx XR-IP-OK r1-smoke.log
	grep -Fx XR-R1-WEB-READY r1-smoke.log
	grep -Fx XR-R1-HTTP-OK r1-smoke.log
	grep -Fx XR-R1-CGI-OK r1-smoke.log
	grep -Fx XR-R1-NEG-OK r1-smoke.log
