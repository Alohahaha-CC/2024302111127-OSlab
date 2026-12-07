# lab2 Makefile —— 在 lab1 基础上并入 Makefile.upgrade 的用户程序内嵌方案。
#
# 三固定项不变: make kernel / make qemu / course_sid.h 依赖。
# 新增: 用户程序 UPROGS 编为平铺二进制, 经 userimg.S 内嵌进内核。

CC   = riscv64-unknown-elf-gcc
LD   = riscv64-unknown-elf-ld
OBJCOPY ?= riscv64-unknown-elf-objcopy
CFLAGS = -Wall -Werror -O -std=gnu99 -mcmodel=medany -ffreestanding \
         -nostdlib -fno-common -ggdb -march=rv64gc -fno-stack-protector -fno-pie
QEMU = qemu-system-riscv64

OBJS = kernel/entry.o kernel/start.o kernel/console.o kernel/printf.o \
       kernel/string.o kernel/spinlock.o kernel/kalloc.o kernel/vm.o kernel/proc.o \
       kernel/trap.o kernel/syscall.o kernel/sysproc.o kernel/sysfile.o \
       kernel/exec.o kernel/plic.o kernel/swtch.o kernel/kernelvec.o \
       kernel/trampoline.o kernel/main.o kernel/bio.o kernel/log.o kernel/fs.o kernel/file.o kernel/sleeplock.o kernel/virtio_disk.o kernel/crash.o

kernel/kernel: $(OBJS) kernel/kernel.ld
	$(LD) -T kernel/kernel.ld -o $@ $(OBJS)

%.o: %.c $(wildcard kernel/*.h)
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

%.o: %.S
	$(CC) $(CFLAGS) -Ikernel -c -o $@ $<

# ---------- 用户程序内嵌方案(Makefile.upgrade 规则, 整段照抄) ----------

UPROGS = sh hi spin badecall bufstorm selftest badaccess memcap selftest3
UPROGS += bench lottery_test stride_test alt
UPROGS += zerocopy cowpair echo cowtest
UPROGS += fsstress cat crashtest fstest

UFLAGS = -Wall -Werror -O -std=gnu99 -mcmodel=medany -ffreestanding \
         -nostdlib -fno-common -ggdb -march=rv64gc \
         -fno-stack-protector -fno-pie -I. -DSID=2024302111127

# usys 桩由 perl 脚本生成(课程赠送, 勿改)
user/usys.S: user/usys.pl
	perl user/usys.pl > user/usys.S

# 用户程序 → 链接(基址 0)→ 平铺二进制
user-flat/%.bin: user/%.c user/user.h user/ulib.c user/printf.c user/usys.S user/common.c
	mkdir -p user-flat
	$(CC) $(UFLAGS) -Iuser -c user/ulib.c   -o user-flat/ulib.o
	$(CC) $(UFLAGS) -Iuser -c user/printf.c -o user-flat/printf.o
	$(CC) $(UFLAGS) -Iuser -c user/usys.S   -o user-flat/usys.o
	$(CC) $(UFLAGS) -Iuser -c user/common.c -o user-flat/common.o
	$(CC) $(UFLAGS) -Iuser -c $<            -o user-flat/$*.o
	$(LD) -T user/user-data.ld -o user-flat/$*.elf \
	    user-flat/$*.o user-flat/ulib.o user-flat/printf.o user-flat/usys.o user-flat/common.o
	$(OBJCOPY) -O binary user-flat/$*.elf $@

# 内嵌程序表(lab3 扩展 ABI): 每项 = start;end;data_start;mem_end;name, 连续存放,
# 各程序二进制随后单独 .incbin; 以 {0,0,0,0} 结尾。表项与二进制分离, find_uprog
# 按 32 + align8(strlen+1) 步进正确定位(data_start/mem_end 从 ELF 符号提取)。
kernel/userimg.S: Makefile tools/gen_userimg.py $(addprefix user-flat/,$(UPROGS:=.bin))
	python3 tools/gen_userimg.py $(UPROGS) > $@.tmp
	mv $@.tmp $@

# ---------- 运行与清理 ----------

# 验收环境固定(排雷环节禁止改动本行以下内容)
qemu: kernel/kernel
	$(QEMU) -machine virt -bios none -kernel kernel/kernel -nographic

clean:
	rm -f kernel/*.o kernel/kernel kernel/userimg.S user/usys.S
	rm -rf user-flat

clean-extra:
	rm -rf user-flat kernel/userimg.S user/usys.S

HOSTCC ?= cc

QEMUOPTS_FS = -global virtio-mmio.force-legacy=false \
              -drive file=fs.img,if=none,format=raw,id=x0 \
              -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0
QEMU += $(QEMUOPTS_FS)

# 保留中间产物 user-flat/%.bin，防止先执行 make fs.img 时被 GNU Make 自动清理
.PRECIOUS: user-flat/%.bin

# 从 user-flat/%.elf 剥离调试段生成精简 ELF 可执行文件 user/_%（匹配 mkfs 的 "user/_name" 规则）
user/_%: user-flat/%.bin
	$(OBJCOPY) -S user-flat/$*.elf $@

mkfs/mkfs: mkfs/mkfs.c kernel/fs.h kernel/param.h kernel/types.h kernel/stat.h kernel/course_sid.h
	mkdir -p mkfs
	$(HOSTCC) -Wall -Werror -I. -o mkfs/mkfs mkfs/mkfs.c

fs.img: mkfs/mkfs $(patsubst %,user/_%,$(UPROGS))
	./mkfs/mkfs fs.img $(patsubst %,user/_%,$(UPROGS))

fsimg: fs.img

qemu: fs.img

ifeq ($(SELFTEST),1)
CFLAGS += -DLAB6_SELFTEST
endif

.PHONY: kernel fsimg
kernel: kernel/kernel
