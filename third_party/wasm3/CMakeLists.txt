# Wasm3 interpreter (MIT) — core only, no WASI.
idf_component_register(
    SRCS
        "source/m3_bind.c"
        "source/m3_code.c"
        "source/m3_compile.c"
        "source/m3_core.c"
        "source/m3_env.c"
        "source/m3_exec.c"
        "source/m3_function.c"
        "source/m3_info.c"
        "source/m3_module.c"
        "source/m3_parse.c"
        "source/m3_validate.c"
    INCLUDE_DIRS
        "source"
)

target_compile_definitions(${COMPONENT_LIB} PUBLIC
    d_m3MaxFunctionStackHeight=128
    d_m3MaxLinearMemoryPages=64
    d_m3MaxConstantTableSize=64
    d_m3VerboseErrorMessages=0
    d_m3FixedHeap=false
)

target_compile_options(${COMPONENT_LIB} PRIVATE
    -Wno-error
    -Wno-unused-function
    -Wno-unused-variable
    -Wno-missing-field-initializers
)
