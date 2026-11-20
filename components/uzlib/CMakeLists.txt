# uzlib 0.1.0 (Zlib license, https://github.com/pfalcon/uzlib): inflate,
# gzip header and checksum sources only.
idf_component_register(
  SRCS "src/adler32.c" "src/crc32.c" "src/tinfgzip.c" "src/tinflate.c"
  INCLUDE_DIRS "src"
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-unused-variable -Wno-implicit-fallthrough)
