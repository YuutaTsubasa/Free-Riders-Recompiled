add_executable(patch_codegen codegen.cpp ../xex_image.cpp
  ${XENONRECOMP_DIR}/XenonRecomp/recompiler.cpp
  ${XENONRECOMP_DIR}/XenonRecomp/recompiler_config.cpp)
target_include_directories(patch_codegen PRIVATE ${XENONRECOMP_DIR}/XenonRecomp)
target_include_directories(patch_codegen PRIVATE ${XENONRECOMP_DIR}/thirdparty/TinySHA1)
target_precompile_headers(patch_codegen PRIVATE ${XENONRECOMP_DIR}/XenonRecomp/pch.h)
target_link_libraries(patch_codegen PRIVATE LibXenonAnalyse XenonUtils fmt::fmt tomlplusplus::tomlplusplus xxHash::xxhash)
target_compile_definitions(patch_codegen PRIVATE XENON_RECOMP_USE_ALIAS)
target_compile_options(patch_codegen PRIVATE /clang:-Wno-switch /clang:-Wno-unused-variable /clang:-Wno-null-arithmetic)
