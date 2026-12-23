# The OpenSSL inside devui.dll: vcpkg install openssl:x64-windows-devui --overlay-triplets=ports/pc/package/vcpkg
# Static, with the static C runtime, for a DLL with nothing to install beside it; and with no path of the machine that built it
# in its error messages.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)
set(VCPKG_C_FLAGS "/DOPENSSL_NO_FILENAMES")
set(VCPKG_CXX_FLAGS "/DOPENSSL_NO_FILENAMES")
