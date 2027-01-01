# nexit's own services. The other directories here are Apple's, for reference;
# what is built of those comes from lib/nextbsd-userland.
#
# Usually run by the repository nexit (target services), which passes the toolchain
# file and NEXIT_APPLE, the tree with Apple's headers and libraries.
cmake_minimum_required(VERSION 3.25)
project(nexit-services LANGUAGES CXX)

set(NEXIT_APPLE "" CACHE PATH "Apple's system layer, as it is to be put in /")
if(NOT EXISTS "${NEXIT_APPLE}/usr/include/launch.h")
  message(FATAL_ERROR "NEXIT_APPLE is '${NEXIT_APPLE}', which has no usr/include/launch.h")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# nexit_service(<name> <libraries>...), in usr/libexec
function(nexit_service name)
  add_executable(${name} ${name}/${name}.cpp)
  target_compile_options(${name} PRIVATE -Wall -Wextra -Wno-missing-field-initializers -fblocks "SHELL:-idirafter ${NEXIT_APPLE}/usr/include")
  target_link_options(${name} PRIVATE "-L${NEXIT_APPLE}/usr/lib/system"
    "LINKER:-rpath,/usr/lib/system" "LINKER:--allow-shlib-undefined")
  target_link_libraries(${name} PRIVATE ${ARGN})
  set_target_properties(${name} PROPERTIES SKIP_BUILD_RPATH ON)
  install(TARGETS ${name} DESTINATION usr/libexec)
endfunction()

nexit_service(deviced -llaunch)
nexit_service(loginwindow -lIOKit -lpam -lcrypt -lutil)
