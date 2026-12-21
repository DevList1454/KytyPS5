#!/usr/bin/env bash
# FSR 4 on Linux: builds ffx-vk-linux (github.com/DuIslingr/ffx-vk-linux, MIT), the small PE loader that runs AMD's
# Windows FSR DLLs in this native process, and puts libffx_vk_linux.so in the emulator's "fsr4" folder.
#   ./get-fsr4-linux.sh [<the emulator's folder>]
#
# In the Linux package (default folder: this script's, the package's) it also downloads AMD's two FSR SDK 2.4 DLLs,
# amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll (Kits/FidelityFX/signedbin of
# github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK, under AMD's licence: LICENSE-AMD-FSR-SDK.md, copied with them),
# into the same fsr4 folder: the package carries nothing of AMD's. The emulator in the package is built with
# ffx-vk-linux's headers, so nothing else is needed. Once is enough.
#
# In a checkout (default folder: _Build/linux, where build-linux.sh puts it) it builds the library only. AMD's DLLs are
# yours to supply there: put the two above in the same fsr4 folder. amdvkffx64.dll from AMD's Windows Adrenalin driver
# is optional in either: when present, the SDK uses its FSR 4 instead. Then build the emulator again (./build-linux.sh:
# CMake finds _Build/deps/ffx-vk-linux).
#
# Then pick "FSR 4" as the upscaler (launcher: Graphics page, with its model, Standard or Lite; or
# KYTY_UPSCALER=fsr KYTY_FSR4=1, with FFXVK_FSR4_MODEL=lite for Lite).
#
# Needs git, cmake with ninja or make, a C++20 compiler, python3, pkg-config and the development packages of Vulkan
# (headers, loader and vk.xml), OpenSSL 3 or newer, libdrm with libdrm_amdgpu, SPIRV-Tools and the SPIR-V headers, e.g.
#   Debian, Ubuntu: sudo apt-get install git cmake make g++ python3 pkg-config libvulkan-dev libssl-dev libdrm-dev \
#                   spirv-tools spirv-headers  (and spirv-tools-dev where the distribution has it)
#   Arch:           sudo pacman -S --needed git cmake make gcc python pkgconf vulkan-headers vulkan-icd-loader openssl \
#                   libdrm spirv-tools spirv-headers
set -euo pipefail
ROOT="$(cd "$(dirname "$(readlink -f "$0")")" && pwd)"
REPO="${FFX_VK_LINUX_REPO:-https://github.com/DuIslingr/ffx-vk-linux}"
# The ffx-vk-linux commit this builds: code from outside this repository that loads AMD's DLLs into the emulator's process,
# so it is pinned, not "whatever the default branch has today": the one built and run with this emulator (FSR 4 and FSR 4
# Lite from the FSR SDK's two DLLs, the driver DLL optional). FFX_VK_LINUX_REF=<full commit id, tag or branch> tries another
# (nothing here has been tested with it). The release workflow builds the package's emulator with this commit's headers.
PINNED_REF=e1d5a415ed78dd5db7c6d00258d06acccb424307
REF="${FFX_VK_LINUX_REF:-$PINNED_REF}"
# AMD's FSR SDK release and its two Vulkan DLLs, by their git blob ids at that tag (checked after the download).
SDK_REPO=https://github.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK
SDK_TAG=v2.4.0
SDK_DLLS=(amd_fidelityfx_loader_vk.dll:fb9877780927cd41ee0a25d5cd9314da118ddd27
	amd_fidelityfx_upscaler_vk.dll:9e2fade37c51fc2fd6323218bf3d736969e9dd2a)

# A checkout (its CMakeLists.txt and the emulator's FSR 4 source beside the script), else the package.
if [ -f "$ROOT/CMakeLists.txt" ] && [ -f "$ROOT/src/local/fsr4-linux.cpp" ]; then
	PACKAGE=0
	EMU="${1:-${KYTY_BUILD_DIR:-$ROOT/_Build/linux}}"
	SRC="$ROOT/_Build/deps/ffx-vk-linux"
else
	PACKAGE=1
	EMU="${1:-$ROOT}"
	[ -d "$EMU" ] || { echo "no folder $EMU" >&2; exit 1; }
	[ -f "$EMU/kyty_emulator" ] || echo "(no kyty_emulator in $EMU: the fsr4 folder goes there anyway)"
	WORK="$(mktemp -d "${TMPDIR:-/tmp}/kyty-fsr4.XXXX")"
	trap 'rm -rf "$WORK"' EXIT
	SRC="$WORK/ffx-vk-linux"
fi
BUILD="$SRC/build"

for tool in git cmake c++ python3 pkg-config; do
	command -v "$tool" >/dev/null 2>&1 || { echo "$tool not found (see the top of this script)." >&2; exit 1; }
done
# CMake's build tool: Ninja where it is installed, else make.
if command -v ninja >/dev/null 2>&1; then
	GENERATOR=Ninja
elif command -v make >/dev/null 2>&1; then
	GENERATOR="Unix Makefiles"
else
	echo "neither ninja nor make found (see the top of this script)." >&2
	exit 1
fi
if [ "$(uname -m)" != "x86_64" ]; then
	echo "ffx-vk-linux loads x86-64 Windows DLLs: this needs Linux on x86-64." >&2
	exit 1
fi

# The development packages, checked before anything is downloaded (CMake does not look for the SPIR-V headers).
missing=()
for module in vulkan libcrypto libdrm libdrm_amdgpu; do
	pkg-config --exists "$module" 2>/dev/null || missing+=("$module (pkg-config)")
done
vk_xml=''
for dir in "${VULKAN_SDK:+$VULKAN_SDK/share/vulkan/registry}" /usr/share/vulkan/registry /usr/local/share/vulkan/registry; do
	[ -n "$dir" ] && [ -f "$dir/vk.xml" ] && { vk_xml="$dir/vk.xml"; break; }
done
[ -n "$vk_xml" ] || missing+=("vk.xml, the Vulkan registry")
printf '#include <spirv/unified1/spirv.hpp11>\n' | c++ -x c++ -std=c++20 -fsyntax-only - 2>/dev/null ||
	missing+=("the SPIR-V headers (spirv/unified1/spirv.hpp11)")
printf '#include <spirv-tools/libspirv.h>\nint main() { return spvContextCreate(SPV_ENV_UNIVERSAL_1_0) == nullptr; }\n' |
	c++ -x c++ -std=c++20 - -o /dev/null -lSPIRV-Tools 2>/dev/null || missing+=("SPIRV-Tools' library and headers")
if [ ${#missing[@]} -gt 0 ]; then
	echo "ffx-vk-linux's build needs (the top of this script names the packages):" >&2
	for item in "${missing[@]}"; do echo "  $item" >&2; done
	exit 1
fi

# Fetch exactly REF (GitHub serves a full commit id as well as a branch or tag) and check it out detached; an existing
# checkout is moved to it, any change to its files dropped. No pull: nothing moves on its own.
if [ -d "$SRC/.git" ]; then
	echo "Updating $SRC"
	git -C "$SRC" checkout -q -- .
	git -C "$SRC" remote set-url origin "$REPO"
else
	mkdir -p "$SRC"
	git -C "$SRC" init -q
	git -C "$SRC" remote add origin "$REPO"
fi
git -C "$SRC" fetch -q --depth 1 origin "$REF"
git -C "$SRC" checkout -q --detach FETCH_HEAD
HEAD_ID="$(git -C "$SRC" rev-parse HEAD)"
if [[ "$REF" =~ ^[0-9a-f]{40}$ && "$HEAD_ID" != "$REF" ]]; then
	echo "ffx-vk-linux: expected $REF, got $HEAD_ID" >&2
	exit 1
fi
echo "ffx-vk-linux $HEAD_ID"
if [ "$HEAD_ID" != "$PINNED_REF" ]; then
	echo "NOTE: this is not the commit this was tested with ($PINNED_REF)." >&2
fi

# (Configured afresh each time: an earlier configuration may name another build tool or compiler.)
rm -rf "$BUILD"
cmake -S "$SRC" -B "$BUILD" -G "$GENERATOR" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build "$BUILD" --target ffx_vk_linux --parallel

mkdir -p "$EMU/fsr4"
cp -f "$BUILD/libffx_vk_linux.so" "$EMU/fsr4/libffx_vk_linux.so"
cp -f "$SRC/LICENSE" "$EMU/fsr4/LICENSE-ffx-vk-linux.txt"
echo
echo "Built: $EMU/fsr4/libffx_vk_linux.so"

if [ "$PACKAGE" = 1 ]; then
	# Only the two DLLs and the licence: a sparse checkout of AMD's release tag, each DLL checked against its blob id.
	echo "Downloading AMD's FSR SDK $SDK_TAG DLLs ($SDK_REPO, about 36 MB)"
	SDK="$WORK/fsr-sdk"
	git clone --quiet --filter=blob:none --no-checkout --depth 1 --branch "$SDK_TAG" "$SDK_REPO" "$SDK"
	paths=(/Kits/FidelityFX/docs/license.md)
	for entry in "${SDK_DLLS[@]}"; do paths+=("/Kits/FidelityFX/signedbin/${entry%%:*}"); done
	git -C "$SDK" sparse-checkout set --no-cone "${paths[@]}"
	git -C "$SDK" checkout --quiet
	for entry in "${SDK_DLLS[@]}"; do
		dll="${entry%%:*}"
		blob="$(git -C "$SDK" rev-parse "HEAD:Kits/FidelityFX/signedbin/$dll" 2>/dev/null || true)"
		[ "$blob" = "${entry#*:}" ] && [ -f "$SDK/Kits/FidelityFX/signedbin/$dll" ] ||
			{ echo "$dll at $SDK_TAG is not the file this was tested with (blob ${blob:-missing})" >&2; exit 1; }
	done
	for entry in "${SDK_DLLS[@]}"; do cp -f "$SDK/Kits/FidelityFX/signedbin/${entry%%:*}" "$EMU/fsr4/"; done
	cp -f "$SDK/Kits/FidelityFX/docs/license.md" "$EMU/fsr4/LICENSE-AMD-FSR-SDK.md"
fi

missing=0
for entry in "${SDK_DLLS[@]}"; do
	dll="${entry%%:*}"
	if [ -f "$EMU/fsr4/$dll" ]; then
		echo "  found   $dll"
	else
		echo "  missing $dll"
		missing=1
	fi
done
if [ -f "$EMU/fsr4/amdvkffx64.dll" ]; then
	echo "  found   amdvkffx64.dll (optional: the SDK uses its FSR 4 instead)"
else
	echo "  no      amdvkffx64.dll (optional: FSR 4 from AMD's SDK DLLs alone)"
fi
if [ "$missing" = 1 ]; then
	echo "Copy the missing DLLs into $EMU/fsr4 (FSR SDK $SDK_TAG, Kits/FidelityFX/signedbin)."
fi
if [ "$PACKAGE" = 1 ]; then
	[ "$missing" = 1 ] || echo "FSR 4 is ready: choose it on the launcher's Graphics page, or KYTY_UPSCALER=fsr KYTY_FSR4=1 ./run_ds.sh"
elif [ ! -f "$ROOT/_Build/linux/build.ninja" ] || ! grep -q "KYTY_FSR4_LINUX" "$ROOT/_Build/linux/build.ninja" 2>/dev/null; then
	echo "The emulator needs building again to include FSR 4: ./build-linux.sh (re-run cmake first if it was configured before: cmake -S . -B _Build/linux)."
fi
