add_library(lcc_ipc STATIC
    include/lcc/ipc/CommandAllowlistValidator.hpp
    include/lcc/ipc/IpcFraming.hpp
    include/lcc/ipc/IpcProtocol.hpp
    include/lcc/ipc/IpcSessionState.hpp
    include/lcc/ipc/MutualSecurityVerifier.hpp
    include/lcc/ipc/NamedPipeClient.hpp
    include/lcc/ipc/NamedPipeServer.hpp
    include/lcc/ipc/PipeDacl.hpp
    src/CommandAllowlistValidator.cpp
    src/IpcFraming.cpp
    src/IpcProtocol.cpp
    src/IpcSessionState.cpp
    src/MutualSecurityVerifier.cpp
    src/NamedPipeClient.cpp
    src/NamedPipeServer.cpp
    src/PipeDacl.cpp
)

add_library(lcc::ipc ALIAS lcc_ipc)

target_include_directories(lcc_ipc
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(lcc_ipc
    PUBLIC
        lcc::core
    PRIVATE
        advapi32
        bcrypt
        crypt32
        wintrust
)

target_compile_definitions(lcc_ipc
    PRIVATE
        LCC_ALLOW_UNSIGNED_IPC_DEV=$<IF:$<BOOL:${LCC_ALLOW_UNSIGNED_IPC_DEV}>,1,0>
        LCC_RELEASE_CERT_SHA256="${LCC_RELEASE_CERT_SHA256}"
)

lcc_apply_compiler_options(lcc_ipc)
