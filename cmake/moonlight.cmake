# moonlight-common-c (GPL-3.0): the streaming protocol of Moonlight (Sunshine / GeForce Experience hosts), with its
# enet (MIT) and nanors (MIT). Built here as one static library, from third_party/moonlight-common-c (see its
# VEYAMUX_README.md). Used by src/Moonlight.cpp.
set(MLC ${CMAKE_SOURCE_DIR}/third_party/moonlight-common-c)
file(GLOB MLC_SRC ${MLC}/src/*.c)
add_library(veyamux_moonlight STATIC ${MLC_SRC}
    ${MLC}/enet/callbacks.c ${MLC}/enet/compress.c ${MLC}/enet/host.c ${MLC}/enet/list.c ${MLC}/enet/packet.c
    ${MLC}/enet/peer.c ${MLC}/enet/protocol.c ${MLC}/enet/unix.c
    ${MLC}/nanors/rs.c ${MLC}/nanors/deps/obl/oblas_common.c ${MLC}/nanors/deps/obl/oblas_lite.c)
set_target_properties(veyamux_moonlight PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(veyamux_moonlight PRIVATE NDEBUG HAS_SOCKLEN_T=1 HAS_FCNTL=1 HAS_IOCTL=1 HAS_POLL=1
    HAS_GETADDRINFO=1 HAS_GETNAMEINFO=1 HAS_GETHOSTBYNAME_R=1 HAS_GETHOSTBYADDR_R=1 HAS_INET_PTON=1 HAS_INET_NTOP=1
    HAS_MSGHDR_FLAGS=1)
target_compile_options(veyamux_moonlight PRIVATE -w)   # third-party code: its warnings are not ours to fix
target_include_directories(veyamux_moonlight SYSTEM PUBLIC ${MLC}/src)
target_include_directories(veyamux_moonlight SYSTEM PRIVATE ${MLC}/enet/include ${MLC}/nanors ${MLC}/nanors/deps
    ${MLC}/nanors/deps/obl)
target_link_libraries(veyamux_moonlight PRIVATE OpenSSL::Crypto Threads::Threads)
