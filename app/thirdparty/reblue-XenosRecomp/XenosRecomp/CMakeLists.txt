project(XenosRecomp)

if (WIN32)
    option(XENOS_RECOMP_DXIL "Generate DXIL shader cache" ON)
    # mk9-lauta (2026-11-16): Direct3D 11's shaders (FXC, from the Windows SDK's d3dcompiler).
    option(XENOS_RECOMP_DXBC "Generate the DXBC shader cache (Direct3D 11)" ON)
endif()

option(XENOS_RECOMP_RENUT "Recompile for reNut (Banjo-Kazooie: Nuts & Bolts)" OFF)

set(SMOLV_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../thirdparty/smol-v/source")

add_executable(XenosRecomp 
    constant_table.h
    dxc_compiler.cpp
    dxc_compiler.h
    main.cpp
    pch.h
    shader.h
    shader_code.h
    shader_recompiler.cpp
    shader_recompiler.h
    "${SMOLV_SOURCE_DIR}/smolv.cpp")

target_link_libraries(XenosRecomp PRIVATE
    Microsoft::DirectXShaderCompiler
    xxHash::xxhash
    libzstd_static
    fmt::fmt)

target_include_directories(XenosRecomp PRIVATE ${SMOLV_SOURCE_DIR})

target_precompile_headers(XenosRecomp PRIVATE pch.h)

if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
    target_compile_options(XenosRecomp PRIVATE -Wno-switch -Wno-unused-variable -Wno-null-arithmetic -fms-extensions)

    include(CheckCXXSymbolExists)
    check_cxx_symbol_exists(_LIBCPP_VERSION version LIBCPP)
    if(LIBCPP)
        # Allows using std::execution
        target_compile_options(XenosRecomp PRIVATE -fexperimental-library)
    endif()
endif()

if (WIN32)
    target_compile_definitions(XenosRecomp PRIVATE _CRT_SECURE_NO_WARNINGS)
    add_custom_command(TARGET XenosRecomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_RUNTIME_DLLS:XenosRecomp> $<TARGET_FILE_DIR:XenosRecomp>
        COMMAND_EXPAND_LISTS
    )
endif()

if (APPLE)
    # macOS: libdxcompiler.dylib's install name is @rpath/...: find it in dxc-bin's lib folder when the tool runs
    get_target_property(XENOS_RECOMP_DXC_LIB Microsoft::DirectXShaderCompiler IMPORTED_LOCATION)
    get_filename_component(XENOS_RECOMP_DXC_DIR "${XENOS_RECOMP_DXC_LIB}" DIRECTORY)
    set_target_properties(XenosRecomp PROPERTIES BUILD_RPATH "${XENOS_RECOMP_DXC_DIR}")
endif()

if (XENOS_RECOMP_DXIL)
    target_compile_definitions(XenosRecomp PRIVATE XENOS_RECOMP_DXIL)
    target_link_libraries(XenosRecomp PRIVATE Microsoft::DXIL)
endif()

if (XENOS_RECOMP_DXBC)
    target_compile_definitions(XenosRecomp PRIVATE XENOS_RECOMP_DXBC)
    target_link_libraries(XenosRecomp PRIVATE d3dcompiler)
endif()

if (XENOS_RECOMP_RENUT)
    target_compile_definitions(XenosRecomp PRIVATE RENUT_RECOMP)
endif()
