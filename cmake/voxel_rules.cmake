# Writes OUT (generated/voxel_rules.h): a number over the sources FILES that say what shapes a building has and how it breaks. Two builds
# that work them out otherwise are never in one room (src/map_data_fingerprint.h), with nobody to remember a version. Line ends count for
# nothing: one commit is one number wherever it is built.
set(all "")
foreach(name IN LISTS FILES)
  file(READ "${SRC}/${name}" text)
  string(REPLACE "\r" "" text "${text}")
  string(APPEND all "${name}\n${text}\n")
endforeach()
string(SHA256 hash "${all}")
string(SUBSTRING "${hash}" 0 16 hash)
set(text "// Generated at build time by cmake/voxel_rules.cmake.\n#pragma once\n#define EDF6_VOXEL_RULES 0x${hash}ull\n")
file(WRITE "${OUT}" "${text}")
