# Checks a built ageland for the names in server_symbols.cmake:
#   cmake -DBINARY=<path to ageland> -P src/cmake/check_server_symbols.cmake
# This is for the GNU Make build, which has no CTest. Pass -DNM=<path> to choose the nm program.
find_program(NM nm)
include("${CMAKE_CURRENT_LIST_DIR}/server_symbols.cmake")
set(REQUIRED_SYMBOLS "${ROTS_SERVER_REQUIRED_SYMBOLS}")
set(FORBIDDEN_PATTERNS "${ROTS_SERVER_REFUSED_SYMBOLS}")
include("${CMAKE_CURRENT_LIST_DIR}/check_binary_symbols.cmake")
