SVBOX_DIR ?= /storage/Users/currentUser/Workspace/svbox
CC ?= clang
CFLAGS ?= -O2 -Wall -Wextra

all: binderd/svbox-binderd propd/svbox-propd netd/svbox-netd audio_hal/audio.primary.svbox.so audio_hal/audio.primary.svbox.32.so audio_hal/svbox-audio-service camera_stub/svbox-cameraserver sensors_hal/svbox-sensors-service codec2_hal/svbox-codec2-service camera_hal/svbox-camera-service graphics_hal/mapper.ranchu.so graphics_hal/mapper.ranchu.32.so graphics_hal/svbox-allocator-service graphics_hal/svbox-composer-service graphics_hal/svbox-keymint-service graphics_hal/vendor_libcutils.so graphics_hal/vendor_libcutils.32.so graphics_hal/vendor_libutils.so graphics_hal/vendor_libutils.32.so

binderd/svbox-binderd: binderd/svbox_binderd.c $(SVBOX_DIR)/src/payload/include/vdev_proto.h
	$(CC) $(CFLAGS) -I$(SVBOX_DIR)/src/payload/include -o $@ $<

propd/svbox-propd: propd/svbox_propd.c
	$(CC) $(CFLAGS) -o $@ $<

netd/svbox-netd: netd/svbox_netd.c $(SVBOX_DIR)/src/payload/include/vdev_proto.h $(SVBOX_DIR)/src/payload/include/net_proto.h
	$(CC) $(CFLAGS) -pthread -I$(SVBOX_DIR)/src/payload/include -o $@ $<

audio_hal/audio.primary.svbox.so: audio_hal/audio_primary_svbox.c
	/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0/sdk/default/openharmony/native/llvm/bin/clang --target=aarch64-linux-android34 -O2 -Wall -Wextra -fPIC -shared -nostdlib -fno-stack-protector -fno-builtin -Wl,-soname,audio.primary.default.so -o $@ $<

audio_hal/audio.primary.svbox.32.so: audio_hal/audio_primary_svbox.c
	/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0/sdk/default/openharmony/native/llvm/bin/clang --target=armv7a-linux-androideabi34 -mfloat-abi=soft -O2 -Wall -Wextra -fPIC -shared -nostdlib -fno-stack-protector -fno-builtin -Wl,-soname,audio.primary.default.so -o $@ $<

audio_hal/svbox-audio-service: audio_hal/svbox_audio_service.cpp
	clang++ -O2 -Wall -Wextra -fPIE -pie -nostdlib -fno-exceptions -fno-rtti -fno-stack-protector -fno-builtin -Wl,--dynamic-linker=/system/bin/linker64 -Wl,-e,_start -Wl,--no-as-needed -o $@ $< rootfs/system/apex/com.android.runtime/lib64/bionic/libc.so rootfs/system/apex/com.android.runtime/lib64/bionic/libdl.so rootfs/system/lib64/libhidlbase.so

camera_stub/svbox-cameraserver: camera_stub/svbox_cameraserver.c
	$(CC) -O2 -Wall -Wextra -fPIE -pie -nostdlib -fno-stack-protector -fno-builtin -Wl,--dynamic-linker=/system/bin/linker64 -Wl,-e,_start -Wl,--no-as-needed -o $@ $< rootfs/system/apex/com.android.runtime/lib64/bionic/libc.so rootfs/system/apex/com.android.runtime/lib64/bionic/libdl.so

sensors_hal/svbox-sensors-service: sensors_hal/svbox_sensors_service.c
	$(CC) -O2 -Wall -Wextra -fPIE -pie -nostdlib -fno-stack-protector -fno-builtin -Wl,--dynamic-linker=/system/bin/linker64 -Wl,-e,_start -Wl,--no-as-needed -o $@ $< rootfs14/system/apex/com.android.runtime/lib64/bionic/libc.so rootfs14/system/apex/com.android.runtime/lib64/bionic/libdl.so

codec2_hal/svbox-codec2-service: codec2_hal/svbox_codec2_service.cpp ohos_bridge/include/ohos_bridge/avcodec_proto.h
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	LIBC_NAME=$$(grep -E '^/system/lib64/libc\.so[[:space:]]' hap/entry/src/main/resources/rawfile/signed_elf_manifest.tsv | head -n 1 | awk '{print $$2}'); \
	LIBDL_NAME=$$(grep -E '^/system/lib64/libdl\.so[[:space:]]' hap/entry/src/main/resources/rawfile/signed_elf_manifest.tsv | head -n 1 | awk '{print $$2}'); \
	LIBC_REAL=$$(readlink -f "$$(find hap -name "$$LIBC_NAME" | head -n 1)"); \
	LIBDL_REAL=$$(readlink -f "$$(find hap -name "$$LIBDL_NAME" | head -n 1)"); \
	TD=$$(mktemp -d); \
	ln -sf "$$LIBC_REAL" "$$TD/libc.so"; \
	ln -sf "$$LIBDL_REAL" "$$TD/libdl.so"; \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang++" --target=aarch64-linux-android34 \
		-std=c++17 -O2 -fPIE -fno-exceptions -fno-rtti -fno-stack-protector \
		-mno-outline-atomics -fno-builtin -nostdlib -Wall -Wextra \
		-Iohos_bridge/include -c codec2_hal/svbox_codec2_service.cpp -o "$$TD/svbox_codec2_service.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -pie --dynamic-linker=/system/bin/linker64 \
		-z now -z relro --entry=_start -L"$$TD" "$$TD/svbox_codec2_service.o" -lc -ldl -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

camera_hal/svbox-camera-service: camera_hal/svbox_camera_service.cpp ohos_bridge/include/ohos_bridge/camera_proto.h
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	LIBC_NAME=$$(grep -E '^/system/lib64/libc\.so[[:space:]]' hap/entry/src/main/resources/rawfile/signed_elf_manifest.tsv | head -n 1 | awk '{print $$2}'); \
	LIBDL_NAME=$$(grep -E '^/system/lib64/libdl\.so[[:space:]]' hap/entry/src/main/resources/rawfile/signed_elf_manifest.tsv | head -n 1 | awk '{print $$2}'); \
	LIBC_REAL=$$(readlink -f "$$(find hap -name "$$LIBC_NAME" | head -n 1)"); \
	LIBDL_REAL=$$(readlink -f "$$(find hap -name "$$LIBDL_NAME" | head -n 1)"); \
	TD=$$(mktemp -d); \
	ln -sf "$$LIBC_REAL" "$$TD/libc.so"; \
	ln -sf "$$LIBDL_REAL" "$$TD/libdl.so"; \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang++" --target=aarch64-linux-android34 \
		-std=c++17 -O2 -fPIE -fno-exceptions -fno-rtti -fno-stack-protector \
		-mno-outline-atomics -fno-builtin -nostdlib -Wall -Wextra \
		-Iohos_bridge/include -c camera_hal/svbox_camera_service.cpp -o "$$TD/svbox_camera_service.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -pie --dynamic-linker=/system/bin/linker64 \
		-z now -z relro --entry=_start -L"$$TD" "$$TD/svbox_camera_service.o" -lc -ldl -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/mapper.ranchu.so: graphics_hal/mapper_ranchu.cpp graphics_hal/svbox_cb_meta.h
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang++" --target=aarch64-linux-android34 \
		-std=c++17 -O2 -fPIC -fno-exceptions -fno-rtti -fno-stack-protector \
		-mno-outline-atomics -fno-builtin -nostdlib -Wall -Wextra \
		-c graphics_hal/mapper_ranchu.cpp -o "$$TD/mapper_ranchu.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -shared -soname mapper.ranchu.so \
		-z now -z relro -Lgpu/ndk_sysroot/sysroot/usr/lib/aarch64-linux-android/33 \
		"$$TD/mapper_ranchu.o" -lc -ldl -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/mapper.ranchu.32.so: graphics_hal/mapper_ranchu.cpp graphics_hal/svbox_cb_meta.h
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang++" --target=armv7a-linux-androideabi34 \
		-mfloat-abi=softfp -mfpu=neon -std=c++17 -O2 -fPIC -fno-exceptions -fno-rtti \
		-fno-stack-protector -fno-builtin -nostdlib -Wall -Wextra \
		-c graphics_hal/mapper_ranchu.cpp -o "$$TD/mapper_ranchu32.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -shared -soname mapper.ranchu.so \
		-z now -z relro -Lrootfs14_3264/system/apex/com.android.runtime/lib/bionic \
		"$$TD/mapper_ranchu32.o" -lc -ldl -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/svbox-allocator-service: graphics_hal/svbox_allocator_service.cpp graphics_hal/svbox_cb_meta.h
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang++" --target=aarch64-linux-android34 \
		-std=c++17 -O2 -fPIE -fno-exceptions -fno-rtti -fno-stack-protector \
		-mno-outline-atomics -fno-builtin -nostdlib -Wall -Wextra \
		-c graphics_hal/svbox_allocator_service.cpp -o "$$TD/svbox_allocator_service.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -pie --dynamic-linker=/system/bin/linker64 \
		-z now -z relro --entry=_start -Lgpu/ndk_sysroot/sysroot/usr/lib/aarch64-linux-android/33 \
		"$$TD/svbox_allocator_service.o" -lc -ldl -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/svbox-composer-service: graphics_hal/svbox_composer_service.cpp graphics_hal/svbox_cb_meta.h
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang++" --target=aarch64-linux-android34 \
		-std=c++17 -O2 -fPIE -fno-exceptions -fno-rtti -fno-stack-protector \
		-mno-outline-atomics -fno-builtin -nostdlib -Wall -Wextra \
		-c graphics_hal/svbox_composer_service.cpp -o "$$TD/svbox_composer_service.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -pie --dynamic-linker=/system/bin/linker64 \
		-z now -z relro --entry=_start -Lgpu/ndk_sysroot/sysroot/usr/lib/aarch64-linux-android/33 \
		"$$TD/svbox_composer_service.o" -lc -ldl -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/svbox-keymint-service: graphics_hal/svbox_keymint_service.cpp
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang++" --target=aarch64-linux-android34 \
		-std=c++17 -O2 -fPIE -fno-exceptions -fno-rtti -fno-stack-protector \
		-mno-outline-atomics -fno-builtin -nostdlib -Wall -Wextra \
		-c graphics_hal/svbox_keymint_service.cpp -o "$$TD/svbox_keymint_service.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -pie --dynamic-linker=/system/bin/linker64 \
		-z now -z relro --entry=_start -Lgpu/ndk_sysroot/sysroot/usr/lib/aarch64-linux-android/33 \
		"$$TD/svbox_keymint_service.o" -lc -ldl -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/vendor_libcutils.so: graphics_hal/svbox_vendor_cutils.c
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang" --target=aarch64-linux-android33 \
		--sysroot=gpu/ndk_sysroot/sysroot -O2 -fPIC -fno-stack-protector \
		-mno-outline-atomics -Wall -Wextra \
		-c graphics_hal/svbox_vendor_cutils.c -o "$$TD/vcutils64.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -shared -soname libcutils.so \
		-z now -z relro -Lgpu/ndk_sysroot/sysroot/usr/lib/aarch64-linux-android/33 \
		"$$TD/vcutils64.o" -lc -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/vendor_libcutils.32.so: graphics_hal/svbox_vendor_cutils.c
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang" --target=armv7a-linux-androideabi33 \
		--sysroot=gpu/ndk_sysroot/sysroot -mfloat-abi=softfp -mfpu=neon -O2 -fPIC \
		-fno-stack-protector -Wall -Wextra \
		-c graphics_hal/svbox_vendor_cutils.c -o "$$TD/vcutils32.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -shared -soname libcutils.so \
		-z now -z relro -Lrootfs14_3264/system/apex/com.android.runtime/lib/bionic \
		"$$TD/vcutils32.o" -lc -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/vendor_libutils.so: graphics_hal/svbox_vendor_utils.c
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang" --target=aarch64-linux-android33 \
		--sysroot=gpu/ndk_sysroot/sysroot -O2 -fPIC -fno-stack-protector \
		-mno-outline-atomics -Wall -Wextra \
		-c graphics_hal/svbox_vendor_utils.c -o "$$TD/vutils64.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -shared -soname libutils.so \
		-z now -z relro -Lgpu/ndk_sysroot/sysroot/usr/lib/aarch64-linux-android/33 \
		"$$TD/vutils64.o" -lc -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

graphics_hal/vendor_libutils.32.so: graphics_hal/svbox_vendor_utils.c
	@CLT=/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0; \
	TD=$$(mktemp -d); \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/clang" --target=armv7a-linux-androideabi33 \
		--sysroot=gpu/ndk_sysroot/sysroot -mfloat-abi=softfp -mfpu=neon -O2 -fPIC \
		-fno-stack-protector -Wall -Wextra \
		-c graphics_hal/svbox_vendor_utils.c -o "$$TD/vutils32.o" && \
	"$$CLT/sdk/default/openharmony/native/llvm/bin/ld.lld" -shared -soname libutils.so \
		-z now -z relro -Lrootfs14_3264/system/apex/com.android.runtime/lib/bionic \
		"$$TD/vutils32.o" -lc -o $@; \
	RC=$$?; rm -rf "$$TD"; exit $$RC

stage-assets: all
	@python3 wifi_service/build.py
	@if [ ! -f ime_bridge/SvboxHostIme.apk ]; then \
		python3 ime_bridge/build.py; \
	fi
	rm -rf hap/entry/libs/arm64-v8a/libsvbox*.so hap/hnp/arm64-v8a/svbox.hnp
	@if [ -f codec2_hal/svbox-codec2-service ]; then \
		mkdir -p hap/entry/libs/arm64-v8a; \
		cp codec2_hal/svbox-codec2-service hap/entry/libs/arm64-v8a/libsvbox_codec2_service.so; \
		ls -lh hap/entry/libs/arm64-v8a/libsvbox_codec2_service.so; \
	fi
	@if [ -f camera_hal/svbox-camera-service ]; then \
		mkdir -p hap/entry/libs/arm64-v8a; \
		cp camera_hal/svbox-camera-service hap/entry/libs/arm64-v8a/libsvbox_camera_service.so; \
		ls -lh hap/entry/libs/arm64-v8a/libsvbox_camera_service.so; \
	fi
	@if [ -f audio_hal/audio.primary.svbox.so ]; then \
		mkdir -p hap/entry/libs/arm64-v8a; \
		cp audio_hal/audio.primary.svbox.so hap/entry/libs/arm64-v8a/libsvbox_audio_primary.so; \
		ls -lh hap/entry/libs/arm64-v8a/libsvbox_audio_primary.so; \
	fi
	@if [ -f gpu/build_guest/out/lib64/hw/gralloc.ranchu.so ]; then \
		mkdir -p hap/entry/libs/arm64-v8a; \
		cp gpu/build_guest/out/lib64/hw/gralloc.ranchu.so hap/entry/libs/arm64-v8a/libsvbox_gralloc_ranchu.so; \
		cp gpu/build_guest/out/lib64/lib_renderControl_enc.so hap/entry/libs/arm64-v8a/libsvbox_renderControl_enc.so; \
		ls -lh hap/entry/libs/arm64-v8a/libsvbox_gralloc_ranchu.so hap/entry/libs/arm64-v8a/libsvbox_renderControl_enc.so; \
	fi
	@if [ -f gpu/build_host/libgfxstream_host.so ]; then \
		mkdir -p hap/entry/libs/arm64-v8a; \
		cp gpu/build_host/libgfxstream_host.so hap/entry/libs/arm64-v8a/libgfxstream_host.so; \
		/data/service/hnp/hmos-clt.org/hmos-clt_1.0.0/sdk/default/openharmony/native/llvm/bin/llvm-strip --strip-unneeded hap/entry/libs/arm64-v8a/libgfxstream_host.so || true; \
		ls -lh hap/entry/libs/arm64-v8a/libgfxstream_host.so; \
	fi
	python3 scripts/stage_bundle_assets.py $(SVBOX_DIR)/build/svbox

stage-hnp: stage-assets

clean:
	rm -f binderd/svbox-binderd propd/svbox-propd netd/svbox-netd audio_hal/audio.primary.svbox.so audio_hal/svbox-audio-service camera_stub/svbox-cameraserver sensors_hal/svbox-sensors-service hap/hnp/arm64-v8a/svbox.hnp

.PHONY: all stage-assets stage-hnp clean
