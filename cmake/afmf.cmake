# afmf-linux (github.com/serialexperimentslainnnn/afmf-linux, MIT, with AMD's FidelityFX optical flow, MIT): an
# AFMF-like frame generation Vulkan layer, built from a pinned commit and shipped next to VeyAmux's own layer
# (share/veyamux/vklayer/afmf). VeyAmux enables it by name, only in its own window, only when the user picks it, and
# only when no afmf-linux is installed on the system (then that one is used). It is its own project, not AMD's.
include(ExternalProject)
set(AFMF_COMMIT bc56e5bd0e3a6c328aedef664d0d36363fb58b36)   # afmf-linux 1.3.1
set(AFMF_OUT "${VKLAYER_DIR}/afmf")
ExternalProject_Add(veyamux_afmf
  GIT_REPOSITORY https://github.com/serialexperimentslainnnn/afmf-linux.git
  GIT_TAG ${AFMF_COMMIT}                                      # (a full commit id: exactly this source)
  GIT_PROGRESS FALSE
  UPDATE_DISCONNECTED TRUE
  CMAKE_ARGS -DCMAKE_BUILD_TYPE=Release -DAFMF_WERROR=OFF
  BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --target afmf-linux
  INSTALL_COMMAND ${CMAKE_COMMAND} -E make_directory ${AFMF_OUT}
    COMMAND ${CMAKE_COMMAND} -E copy <BINARY_DIR>/layer/libafmf-linux.so ${AFMF_OUT}/libafmf-linux.so
    COMMAND ${CMAKE_COMMAND} -E copy <SOURCE_DIR>/LICENSE ${AFMF_OUT}/LICENSE
    COMMAND ${CMAKE_COMMAND} -E copy <SOURCE_DIR>/shaders/fidelityfx/LICENSE.txt ${AFMF_OUT}/LICENSE-FidelityFX.txt
  BUILD_BYPRODUCTS ${AFMF_OUT}/libafmf-linux.so)
# an explicit layer (enabled by VeyAmux by name), with the library next to the manifest
file(WRITE "${AFMF_OUT}/afmf-linux.json" [=[{
    "file_format_version": "1.0.0",
    "layer": {
        "name": "VK_LAYER_AFMF",
        "type": "GLOBAL",
        "library_path": "./libafmf-linux.so",
        "api_version": "1.3.0",
        "implementation_version": "5",
        "description": "afmf-linux 1.3.1 (bundled with VeyAmux): AFMF-style frame generation, not made by AMD",
        "functions": { "vkNegotiateLoaderLayerInterfaceVersion": "vkNegotiateLoaderLayerInterfaceVersion" }
    }
}
]=])
add_dependencies(veyamux veyamux_afmf)
install(FILES ${AFMF_OUT}/libafmf-linux.so ${AFMF_OUT}/afmf-linux.json ${AFMF_OUT}/LICENSE ${AFMF_OUT}/LICENSE-FidelityFX.txt
        DESTINATION ${CMAKE_INSTALL_DATADIR}/veyamux/vklayer/afmf)
