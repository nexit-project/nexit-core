# nexit-core, built on Linux:
#
#   cmake --preset default
#   cmake --build --preset kernel
#
# FreeBSD has its own build system, so the kernel targets run build/kernel.sh.
cmake_minimum_required(VERSION 3.25)

# There is no code of our own yet. Enable C and CXX here when there is.
project(nexit LANGUAGES NONE)

if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "nexit is built on Linux; on Windows use WSL 2.")
endif()
if(CMAKE_BINARY_DIR STREQUAL CMAKE_SOURCE_DIR)
  message(FATAL_ERROR "Build outside the sources: cmake --preset default")
endif()

# For our own code. FreeBSD and Apple code keeps the standards it was written
# for, so these are not passed to their builds.
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# FreeBSD stable/15 comes with this version of LLVM.
set(NEXIT_LLVM 21 CACHE STRING "LLVM version")
set(NEXIT_LLVM_BIN "" CACHE PATH
    "Directory with clang and ld.lld (empty: /usr/lib/llvm-<version>/bin)")
set(NEXIT_JOBS "" CACHE STRING "Parallel jobs (empty: one for each processor)")
option(NEXIT_MODULES "Also build the kernel modules, which takes much longer" OFF)

if(NEXIT_LLVM_BIN)
  set(llvm_bin "${NEXIT_LLVM_BIN}")
else()
  set(llvm_bin "/usr/lib/llvm-${NEXIT_LLVM}/bin")
endif()

if(NEXIT_JOBS)
  set(jobs "${NEXIT_JOBS}")
else()
  cmake_host_system_information(RESULT jobs QUERY NUMBER_OF_LOGICAL_CORES)
endif()

# Adds a target that runs one command of build/kernel.sh. The script keeps track
# of what is up to date, so the targets always run it.
function(nexit_kernel_target name command kernconf comment)
  add_custom_target(${name}
    COMMAND ${CMAKE_COMMAND} -E env
      KERNCONF=${kernconf}
      TARGET=amd64
      TARGET_ARCH=amd64
      LLVM=${NEXIT_LLVM}
      LLVM_BIN=${llvm_bin}
      BUILD_DIR=${CMAKE_BINARY_DIR}/kernel
      JOBS=${jobs}
      MODULES=$<BOOL:${NEXIT_MODULES}>
      sh ${CMAKE_SOURCE_DIR}/build/kernel.sh ${command}
    COMMENT "${comment}"
    USES_TERMINAL
    VERBATIM)
endfunction()

nexit_kernel_target(check check NEXIT "Checking the build tools")
nexit_kernel_target(prepare prepare NEXIT "Preparing the FreeBSD sources")
nexit_kernel_target(kernel kernel NEXIT "Building the kernel NEXIT")
nexit_kernel_target(kernel-debug kernel NEXIT-DEBUG "Building the kernel NEXIT-DEBUG")
nexit_kernel_target(kernel-distclean distclean NEXIT "Deleting the kernel sources and objects")

# The tests in tests/, cross-compiled for nexit, see build/tests.sh.
add_custom_target(tests
  COMMAND ${CMAKE_COMMAND} -E env
    LLVM=${NEXIT_LLVM}
    LLVM_BIN=${llvm_bin}
    BUILD_DIR=${CMAKE_BINARY_DIR}/tests
    sh ${CMAKE_SOURCE_DIR}/build/tests.sh build
  COMMENT "Building the tests"
  USES_TERMINAL
  VERBATIM)

# Boots the kernel NEXIT in QEMU, see build/qemu.sh: qemu with the console in the
# terminal, qemu-smoke without a terminal until the login prompt, qemu-test
# runs the tests.
foreach(command run smoke test)
  if(command STREQUAL "run")
    set(name qemu)
  else()
    set(name qemu-${command})
  endif()
  add_custom_target(${name}
    COMMAND ${CMAKE_COMMAND} -E env
      KERNCONF=NEXIT
      TARGET=amd64
      TARGET_ARCH=amd64
      KERNEL_BUILD_DIR=${CMAKE_BINARY_DIR}/kernel
      BUILD_DIR=${CMAKE_BINARY_DIR}/qemu
      TESTS_OUT=${CMAKE_BINARY_DIR}/tests/out
      sh ${CMAKE_SOURCE_DIR}/build/qemu.sh ${command}
    COMMENT "Booting the kernel NEXIT in QEMU"
    USES_TERMINAL
    VERBATIM)
  add_dependencies(${name} kernel)
endforeach()
add_dependencies(qemu-test tests)
