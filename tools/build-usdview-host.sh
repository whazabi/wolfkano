#!/bin/sh
# Builds the Python-enabled OpenUSD 26.08 usdview host with MaterialX (hdMtlx,
# usdMtlx) that hdWolfi needs, plus the plugin against it, on Linux.
#
#   tools/build-usdview-host.sh [PREFIX]
#
# PREFIX defaults to ~/opt/openusd/26.08-mtlx. The build reuses:
# - the OpenUSD checkout in $OPENUSD_SOURCE (default ~/git/OpenUSD, tag v26.08)
#   with vcpkg's usd port patches, as the vcpkg package is built;
# - the renderer's vcpkg tree (build/vcpkg_installed, from `make configure`):
#   TBB, OpenSubdiv, shaderc, VMA and the shared MaterialX 1.39.5 that the
#   plugin links, so one MaterialX registry serves hdMtlx and the engine;
# - the Python 3.12 runtime with PySide6, PyOpenGL and Jinja2 of an existing
#   install ($HOST_PYTHON, default /opt/openusd/26.08/python), linked as
#   PREFIX/python.
# Trees go to build-hydra-2608-mtlx/ (src, build, wolfi-build); an existing
# source tree is reused, so reruns are incremental.
set -eu

repo=$(cd "$(dirname "$0")/.." && pwd)
prefix=${1:-$HOME/opt/openusd/26.08-mtlx}
source_repo=${OPENUSD_SOURCE:-$HOME/git/OpenUSD}
python_root=${HOST_PYTHON:-/opt/openusd/26.08/python}
vcpkg_root=${VCPKG_ROOT:-$HOME/git/vcpkg}
vcpkg_installed=$repo/build/vcpkg_installed
triplet=$vcpkg_installed/x64-linux
work=$repo/build-hydra-2608-mtlx
jobs=${JOBS:-12}  # Debug USD sources need up to ~3.5 GB each to compile.

test -d "$triplet/share/MaterialX" || {
  echo "missing $triplet: run 'make configure' first" >&2; exit 1; }
test -x "$python_root/bin/python3.12" || {
  echo "missing Python runtime $python_root/bin/python3.12" >&2; exit 1; }
mkdir -p "$work"

if [ ! -d "$work/src" ]; then
  git -C "$source_repo" archive --format=tar --prefix=src/ v26.08 | tar -x -C "$work"
  for patch in "$vcpkg_root"/ports/usd/*.patch; do
    patch -d "$work/src" -p1 -s < "$patch"
  done
  # As vcpkg's usd portfile does after patching.
  rm -f "$work/src/cmake/modules/FindOpenColorIO.cmake" \
    "$work/src/pxr/imaging/hgiVulkan/vk_mem_alloc.cpp" \
    "$work/src/pxr/imaging/hgiVulkan/vk_mem_alloc.h"
fi

# usdview's UI files compile with pyside6-uic from the host Python, not one on PATH.
cat > "$work/pyside6-uic" <<EOF
#!/bin/sh
export PYTHONNOUSERSITE=1
exec "$python_root/bin/python3.12" -c 'import sys; from PySide6.scripts.pyside_tool import uic; sys.exit(uic())' "\$@"
EOF
chmod +x "$work/pyside6-uic"

cmake -S "$work/src" -B "$work/build" -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$vcpkg_root/scripts/buildsystems/vcpkg.cmake" \
  -DVCPKG_TARGET_TRIPLET=x64-linux -DVCPKG_MANIFEST_MODE=OFF \
  -DVCPKG_INSTALLED_DIR="$vcpkg_installed" \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG="-O0 -g1" -DCMAKE_C_FLAGS_DEBUG="-O0 -g1" \
  -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_BINDIR=bin -DCMAKE_INSTALL_LIBDIR=lib \
  -DPXR_BUILD_IMAGING=ON -DPXR_BUILD_USD_IMAGING=ON -DPXR_ENABLE_GL_SUPPORT=ON \
  -DPXR_ENABLE_VULKAN_SUPPORT=ON -DPXR_ENABLE_MATERIALX_SUPPORT=ON \
  -DPXR_BUILD_OPENIMAGEIO_PLUGIN=OFF -DPXR_BUILD_USD_TOOLS=ON -DPXR_BUILD_USDVIEW=ON \
  -DPXR_BUILD_EXEC=OFF -DPXR_BUILD_DOCUMENTATION=OFF -DPXR_BUILD_EXAMPLES=OFF \
  -DPXR_BUILD_TESTS=OFF -DPXR_BUILD_TUTORIALS=OFF \
  -DPXR_BUILD_ALEMBIC_PLUGIN=OFF -DPXR_BUILD_DRACO_PLUGIN=OFF \
  -DPXR_BUILD_EMBREE_PLUGIN=OFF -DPXR_BUILD_PRMAN_PLUGIN=OFF \
  -DPXR_ENABLE_OPENVDB_SUPPORT=OFF -DPXR_ENABLE_PTEX_SUPPORT=OFF \
  -DPXR_PREFER_SAFETY_OVER_SPEED=ON \
  -DPXR_ENABLE_PYTHON_SUPPORT=ON -DPXR_USE_DEBUG_PYTHON=OFF \
  -DPython3_EXECUTABLE="$python_root/bin/python3.12" \
  -DPython3_LIBRARY="$python_root/lib/libpython3.12.so" \
  -DPython3_INCLUDE_DIR="$python_root/include/python3.12" \
  -DPYSIDEUICBINARY="$work/pyside6-uic"
ninja -C "$work/build" -j "$jobs"
cmake --install "$work/build" > "$work/install.log"

# MaterialX runtime (USD links it from the vcpkg tree) and standard library.
for name in Core Format GenShader GenHw GenGlsl GenSlang Render RenderHw RenderGlsl; do
  cp -a "$triplet"/debug/lib/libMaterialX$name.so* "$prefix/lib/"
done
mkdir -p "$prefix/libraries"
cp -a "$triplet/share/materialx/libraries/." "$prefix/libraries/"
ln -sfn "$python_root" "$prefix/python"

# The plugin, against this USD.
cmake -S "$repo" -B "$work/wolfi-build" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_TOOLCHAIN_FILE="$vcpkg_root/scripts/buildsystems/vcpkg.cmake" \
  -DVCPKG_TARGET_TRIPLET=x64-linux -DVCPKG_MANIFEST_MODE=OFF \
  -DVCPKG_INSTALLED_DIR="$vcpkg_installed" -Dpxr_DIR="$prefix/share/pxr"
cmake --build "$work/wolfi-build" --target hdWolfi
cmake --install "$work/wolfi-build" --component HdWolfiPlugin --prefix "$prefix"

# Replace build-tree run paths with prefix-relative ones.
cd "$prefix"
find . -path ./python -prune -o -type f \( -name '*.so' -o -name '*.so.*' -o -perm -u+x \) -print |
while read -r file; do
  file -b "$file" | grep -q ELF || continue
  dir=$(dirname "$file")
  patchelf --set-rpath \
    "\$ORIGIN/$(realpath -s --relative-to="$dir" lib):\$ORIGIN/$(realpath -s --relative-to="$dir" python/lib)" \
    "$file"
done

# Launchers: usdview, testusdview, usdview-wolfi and usdpython.
mkdir -p launchers
write_launcher() {  # name, command
  cat > "launchers/$1" <<EOF
#!/bin/sh
set -eu
prefix=\${USDVIEW_PREFIX:-\$(cd "\$(dirname "\$0")/.." && pwd)}
# usdview uses an OpenGL Qt widget; keep Qt and PyOpenGL on the same API.
export QT_QPA_PLATFORM=\${QT_QPA_PLATFORM:-xcb}
if [ "\$QT_QPA_PLATFORM" = xcb ]; then
    export QT_XCB_GL_INTEGRATION=\${QT_XCB_GL_INTEGRATION:-xcb_glx}
    export PYOPENGL_PLATFORM=\${PYOPENGL_PLATFORM:-glx}
fi
export PYTHONNOUSERSITE=1
export PYTHONPATH="\$prefix/lib/python3.12/site-packages"
export LD_LIBRARY_PATH="\$prefix/lib:\$prefix/python/lib\${LD_LIBRARY_PATH:+:\$LD_LIBRARY_PATH}"
export PXR_PLUGINPATH_NAME="\$prefix/plugin/usd/hdWolfi/resources\${PXR_PLUGINPATH_NAME:+:\$PXR_PLUGINPATH_NAME}"
# hdMtlx and usdMtlx otherwise look in the build-time vcpkg tree.
export PXR_MTLX_STDLIB_SEARCH_PATHS="\$prefix/libraries\${PXR_MTLX_STDLIB_SEARCH_PATHS:+:\$PXR_MTLX_STDLIB_SEARCH_PATHS}"
exec "\$prefix/python/bin/python3.12" $2 "\$@"
EOF
  chmod +x "launchers/$1"
}
write_launcher usdview '"$prefix/bin/usdview"'
write_launcher testusdview '"$prefix/bin/testusdview"'
write_launcher usdview-wolfi '"$prefix/bin/usdview" --renderer WOLFI'
write_launcher usdpython ''
echo "Installed to $prefix; run $prefix/launchers/usdview"
