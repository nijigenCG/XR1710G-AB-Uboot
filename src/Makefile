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


system.pagesync: base.ok
	cp -a root labroot
	for p in sbin/sysupgrade sbin/firstboot sbin/factoryreset usr/sbin/fw_setenv usr/libexec/rpcd/luci.airoha_{factory,recovery}; do test -e labroot/$$p; ln -sfn /bin/false labroot/$$p; done
	unsquashfs4 -processors 2 -no-progress -pf original.pf rootfs-1
	LC_ALL=C sed -E '1,/^#$$/s@^(sbin/(sysupgrade|firstboot|factoryreset)|usr/sbin/fw_setenv|usr/libexec/rpcd/luci.airoha_(factory|recovery)) [RS] ([0-9]+) .*@\1 S \4 777 0 0 /bin/false@' original.pf > lab.pf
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
	fdtput -t s $*.dtb /soc/spi@1fa10000/nand@0/partitions/partition@700000/volumes/ubi-volume-fit volname fit_$$slot
	$(ITS) -D XR1710G-LAB-$* -r system -d $*.dtb -o $*.its
	mkimage -E -B 0x1000 -p 0x1000 -f $*.its $@
	test "$$(stat -c %s $@)" -le 67108864

.PHONY: smoke
smoke: all
	python3 "$(SRC)inspect_fit.py"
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

http.img.lab: $(SRC)http-last-header.patch $(SRC)http-lab.patch
transfer.img.lab http.img.lab: $(SRC)transfer-lab.patch
qdma.img.lab transfer.img.lab http.img.lab: $(SRC)qdma-lab.patch
wan.img.lab qdma.img.lab transfer.img.lab http.img.lab: $(SRC)wan-lab.patch
u-boot.img.lab wan.img.lab qdma.img.lab transfer.img.lab http.img.lab: $(SRC)xrboot.c $(SRC)lab-factory.patch $(SRC)Makefile $(SRC)10g.patch
	echo "$(UB_SHA)  $(UB_TAR)" | sha256sum -c -
	mkdir upstream
	tar xzf "$(UB_TAR)" -C upstream --strip-components=1
	cp "$(SRC)xrboot.c" upstream/board/airoha/an7581/
	patch -d upstream -p1 < "$(SRC)lab-factory.patch"
	patch -d upstream -p1 --fuzz=0 < "$(SRC)10g.patch"
	@if test "$@" != u-boot.img.lab; then patch -d upstream -p1 --fuzz=0 < "$(SRC)wan-lab.patch"; else echo 'obj-y += xrboot.o' >> upstream/board/airoha/an7581/Makefile; fi
	@if test -n "$(filter qdma.img.lab transfer.img.lab http.img.lab,$@)"; then patch -d upstream -p1 --fuzz=0 < "$(SRC)qdma-lab.patch"; fi
	@if test -n "$(filter transfer.img.lab http.img.lab,$@)"; then patch -d upstream -p1 --fuzz=0 < "$(SRC)transfer-lab.patch"; fi
	if test "$@" = http.img.lab; then for p in http-last-header http-lab; do patch -d upstream -p1 --fuzz=0 < "$(SRC)$$p.patch"; done; fi
	$(MAKE) -C upstream xr1710g_defconfig
	grep -qx CONFIG_ENV_REDUNDANT=y upstream/.config
	grep -qx CONFIG_ENV_IS_IN_UBI=y upstream/.config
	grep -qx '# CONFIG_ENV_UBI_VOLUME_CREATE is not set' upstream/.config
	$(MAKE) -C upstream -j5
	grep -w $(if $(filter wan.img.lab qdma.img.lab transfer.img.lab http.img.lab,$@),xr_net_snapshot,do_xrboot) upstream/u-boot.sym
	test "$$(stat -c %s upstream/u-boot.img)" -le 1048576
	cp upstream/u-boot.img $@

# RAM test only. Reuse the verified XR1710G control DT and shim, no slot prefix.
xr10g-ram.fit.lab: u-boot.img.lab
xrwan-ram.fit.lab: wan.img.lab
xrqdma-ram.fit.lab: qdma.img.lab
xrtransfer-ram.fit.lab: transfer.img.lab
xrhttp-ram.fit.lab: http.img.lab
xr10g-ram.fit.lab xrwan-ram.fit.lab xrqdma-ram.fit.lab xrtransfer-ram.fit.lab xrhttp-ram.fit.lab:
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
test-qdma: qdma.img.lab
	sed -n '/^#define QDMA_DESC_.*_MASK /p; /^static int airoha_eth_recv_qdma(/,/^}/ { /desc = &q->desc\[q->head\];/,/msg1 = le32_to_cpu(desc->msg1);/ { /msg1 = le32_to_cpu(desc->msg1);/!p; }; }' upstream/drivers/net/airoha_eth.c > rx_path.h
	$(CC) -I. -std=c11 -Wall -Wextra -Werror "$(SRC)test_qdma.c" -o test-qdma.bin
	./test-qdma.bin

.PHONY: test-transfer test-http
test-transfer: transfer.img.lab
test-http: http.img.lab
test-transfer test-http:
	awk '/^#define XR_BYTES /,/^static bool xr_bad/ {print} /^(err_t|void) httpd_post_(begin|receive_data|finished)\(/ {fn=1} fn {print; if (/^(    |\t)}$$/) {print "}"; fn=0}}' upstream/net/lwip/httpd_recovery.c > xr3_callbacks.h
	$(CC) -I. -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -O2 "$(SRC)test_transfer.c" -lz -o test-transfer.bin
	./test-transfer.bin
	@if test "$@" = test-http; then $(MAKE) -f "$(SRC)Makefile" parser-test; fi

.PHONY: parser-test
parser-test:
	for variant in baseline fixed; do \
	  cp upstream/lib/lwip/lwip/src/apps/http/httpd.c httpd-test.c; \
	  flags=""; if test "$$variant" = baseline; then patch -R --fuzz=0 httpd-test.c < "$(SRC)http-last-header.patch"; flags=-DBASELINE; fi; \
	  awk '/^lwip_strni*str\(/ {print "static char *"; fn=1} fn {print} /^}/ {fn=0}' upstream/lib/lwip/lwip/src/core/def.c > http_parser.h; \
	  echo 'static err_t' >> http_parser.h; sed -n '/^http_post_request(/,/^}/p' httpd-test.c >> http_parser.h; \
	  $(CC) -I. -std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-variable $$flags "$(SRC)test_http.c" -o parser-test.bin; \
	  ./parser-test.bin; \
	done
