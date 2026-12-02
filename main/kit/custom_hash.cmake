# Writes ${OUT}: the identity of main/custom/** as 8 hex digits.
# Same rule as the Skill's scripts/ip29lib.py custom_hash(): every file below
# ROOT whose path has no component starting with '.', sorted by relative path;
# SHA-256 over "<relative path>\n<sha256 of the file>\n" for each, first 8 hex.
file(GLOB_RECURSE files RELATIVE "${ROOT}" "${ROOT}/*")
list(SORT files)
set(manifest "")
set(count 0)
foreach(f IN LISTS files)
  if(f MATCHES "(^|/)[.]")
    continue()
  endif()
  file(SHA256 "${ROOT}/${f}" digest)
  string(APPEND manifest "${f}\n${digest}\n")
  math(EXPR count "${count} + 1")
endforeach()
string(SHA256 all "${manifest}")
string(SUBSTRING "${all}" 0 8 short)
file(WRITE "${OUT}.tmp" "#define IP29_CUSTOM_HASH \"${short}\"\n#define IP29_CUSTOM_FILES ${count}\n")
configure_file("${OUT}.tmp" "${OUT}" COPYONLY)
