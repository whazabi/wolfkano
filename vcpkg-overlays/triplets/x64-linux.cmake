set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

set(VCPKG_CMAKE_SYSTEM_NAME Linux)


# whazabi overlay: USD is always shared, and libusd_hdMtlx.so links MaterialX.
# A static MaterialX would be duplicated in hdWolfi with separate registries.
if(PORT STREQUAL "materialx")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()
