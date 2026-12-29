# The version made from a tag (cmake/FVGitVersion.cmake), for final and
# pre-release tags: cmake -DWORK_DIR=... -P check_git_version.cmake
# Reads the tags from a .git_archival.txt, so it needs no git repository.
cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/FVGitVersion.cmake")

file(MAKE_DIRECTORY "${WORK_DIR}")

function(check describe expected numeric)
  file(WRITE "${WORK_DIR}/.git_archival.txt" "describe-name: ${describe}\n")
  unset(FV_VERSION)
  fv_version_from_git("${WORK_DIR}")
  if(NOT FV_VERSION STREQUAL expected OR NOT FV_VERSION_NUMERIC STREQUAL numeric)
    message(SEND_ERROR "${describe}: got ${FV_VERSION} (${FV_VERSION_NUMERIC}), expected ${expected} (${numeric})")
  endif()
endfunction()

check("v0.1.0" "0.1.0" "0.1.0")
check("v1.2" "1.2" "1.2.0")
check("v0.1.0-3-gabc1234" "0.1.0.post3+gabc1234" "0.1.0")
check("v0.1.0-alpha" "0.1.0a0" "0.1.0")
check("v0.1.0-alpha.1" "0.1.0a1" "0.1.0")
check("v0.1.0-alpha.1-0-gabc1234" "0.1.0a1" "0.1.0")
check("v0.1.0-alpha.1-3-gabc1234" "0.1.0a1.post3+gabc1234" "0.1.0")
check("v0.1.0a2" "0.1.0a2" "0.1.0")
check("v0.1.0-beta.10" "0.1.0b10" "0.1.0")
check("v1.0.0rc1" "1.0.0rc1" "1.0.0")
check("v1.0.0-RC.2" "1.0.0rc2" "1.0.0")
