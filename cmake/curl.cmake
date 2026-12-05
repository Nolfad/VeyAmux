# libcurl 8.11.1, built into VeyAmux (static): PlayStation Remote Play over the internet needs libcurl's WebSocket
# support (chiaki-ng's hole punching talks to PSN's push service over wss://), which Ubuntu's libcurl 8.5 (the
# AppImage's build system) is built without. Only HTTP(S) and WebSockets, with the system's OpenSSL and zlib.
include(FetchContent)
set(BUILD_CURL_EXE OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(BUILD_LIBCURL_DOCS OFF CACHE BOOL "" FORCE)
set(BUILD_MISC_DOCS OFF CACHE BOOL "" FORCE)
set(ENABLE_CURL_MANUAL OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CURL_ENABLE_EXPORT_TARGET OFF CACHE BOOL "" FORCE)
set(CURL_USE_OPENSSL ON CACHE BOOL "" FORCE)
set(HTTP_ONLY ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_WEBSOCKETS OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBSSH2 OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBSSH OFF CACHE BOOL "" FORCE)
set(USE_LIBIDN2 OFF CACHE BOOL "" FORCE)
set(CURL_BROTLI OFF CACHE BOOL "" FORCE)
set(CURL_ZSTD OFF CACHE BOOL "" FORCE)
set(USE_NGHTTP2 OFF CACHE BOOL "" FORCE)
set(CURL_DISABLE_LDAP ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
set(PICKY_COMPILER OFF CACHE BOOL "" FORCE)
FetchContent_Declare(veyamux_curl
  URL https://github.com/curl/curl/releases/download/curl-8_11_1/curl-8.11.1.tar.xz
  URL_HASH SHA256=c7ca7db48b0909743eaef34250da02c19bc61d4f1dcedd6603f109409536ab56
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  EXCLUDE_FROM_ALL)
set(_veyamux_bsl ${BUILD_SHARED_LIBS})
FetchContent_MakeAvailable(veyamux_curl)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set_target_properties(libcurl_static PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT TARGET CURL::libcurl)
  add_library(CURL::libcurl ALIAS libcurl_static)
endif()
set(CURL_FOUND TRUE)
