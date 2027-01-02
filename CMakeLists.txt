cmake_minimum_required(VERSION 3.28)

if(POLICY CMP0167)
    cmake_policy(SET CMP0167 NEW)
endif()

project(5gc-r19
    VERSION 0.4.0
    DESCRIPTION "5G Advanced Core and Charging R-19"
    LANGUAGES CXX C
)
# C is needed only for libs/ngap-generated's asn1c output (ADR-0030) -- every NF/lib's own code
# remains C++23; this doesn't relax that.

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# ADR-0482: no C++20 modules here, so no module dependency scanning. With GCC >= 14 CMake otherwise
# adds -fmodules-ts/-fmodule-mapper/-fdeps-format to every compile command (and ~560 scan steps to
# the build); clang-tidy rejects those GCC-only flags, failing every file in the lint job.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

option(5GC_ENABLE_ASAN "Build with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(5GC_ENABLE_TSAN "Build with ThreadSanitizer" OFF)
option(5GC_BUILD_TESTS "Build tests" ON)
option(5GC_ENABLE_FUZZING "Build libFuzzer harnesses for codec decode paths (tests/fuzz/) -- requires clang" OFF)

add_library(5gc_project_options INTERFACE)
target_compile_options(5gc_project_options INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
)

if(5GC_ENABLE_ASAN AND 5GC_ENABLE_TSAN)
    message(FATAL_ERROR "5GC_ENABLE_ASAN and 5GC_ENABLE_TSAN are mutually exclusive")
endif()

if(5GC_ENABLE_ASAN)
    target_compile_options(5gc_project_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(5gc_project_options INTERFACE -fsanitize=address,undefined)
endif()

if(5GC_ENABLE_TSAN)
    target_compile_options(5gc_project_options INTERFACE -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(5gc_project_options INTERFACE -fsanitize=thread)
endif()

if(5GC_ENABLE_FUZZING)
    if(5GC_ENABLE_ASAN OR 5GC_ENABLE_TSAN)
        message(FATAL_ERROR "5GC_ENABLE_FUZZING is mutually exclusive with 5GC_ENABLE_ASAN/5GC_ENABLE_TSAN -- libFuzzer harnesses carry their own -fsanitize=fuzzer,address")
    endif()
    if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        message(FATAL_ERROR "5GC_ENABLE_FUZZING requires Clang (libFuzzer is a Clang/LLVM-only sanitizer, see tests/fuzz/CMakeLists.txt)")
    endif()
endif()

include(CTest)
# ADR-0982: ctest asks each test program for its tests when it starts. In the default mode the build
# asks, and CMake 4.4 lets all programs of one folder write their list to the same file, so in a
# parallel build one program could get the list of another: tests were skipped and nobody was told.
set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)

add_subdirectory(libs/nf-config) # ADR-0449: sbi-core now links nf_config, so it must exist first
add_subdirectory(libs/sbi-core)
add_subdirectory(libs/sbi-generated)
add_subdirectory(libs/tmf-generated) # ADR-0568: TM Forum DTOs (TMF640, ADR-0558)
add_subdirectory(libs/tmf-core) # ADR-0612: shared TM Forum Error helper (BSS SBI-03)
add_subdirectory(libs/sa5-generated) # ADR-0740: SA5 management DTOs (TS 28.550/28.532/28.623)
add_subdirectory(libs/mns-core) # ADR-0935: management of slices and of NFs (TS 28.532 ProvMnS)
add_subdirectory(libs/aka-crypto)
add_subdirectory(libs/nas-alg-provider) # ADR-0479
add_subdirectory(libs/ngap-generated)
add_subdirectory(libs/ngap-core)
add_subdirectory(libs/li-generated)
add_subdirectory(libs/li-core)
add_subdirectory(libs/li-poi)
add_subdirectory(libs/li-mdf-store)
add_subdirectory(libs/pfcp-core)
add_subdirectory(libs/nas-json)
add_subdirectory(libs/gtpv2c-core)
add_subdirectory(libs/bss-sid)
add_subdirectory(libs/diameter-core)
add_subdirectory(libs/ss7-core)
add_subdirectory(libs/tcap-core)
add_subdirectory(libs/cap-core)
add_subdirectory(libs/map-core)
add_subdirectory(libs/tbcd-core)
add_subdirectory(libs/sms-core) # ADR-0486
add_subdirectory(libs/sms-routing) # ADR-1106
add_subdirectory(libs/event-charging) # ADR-0926
add_subdirectory(libs/exposure-charging) # ADR-0996
add_subdirectory(libs/app-keys) # ADR-0928
add_subdirectory(libs/ue-tracking) # ADR-0978
add_subdirectory(libs/mbs-policy) # ADR-1095
add_subdirectory(libs/uas-core) # UUAA, TS 23.256
add_subdirectory(libs/capif-aef) # API exposing function of CAPIF, TS 23.222 6.3.4
add_subdirectory(libs/ims-sip) # ADR-0823: after aka-crypto, which it links
add_subdirectory(libs/tap3-core)
add_subdirectory(libs/event-bus)
add_subdirectory(libs/ike-core) # ADR-0887
add_subdirectory(libs/aiot-core) # ADR-0979
add_subdirectory(libs/data-channel) # ADR-1104
add_subdirectory(libs/non3gpp-gateway)
add_subdirectory(nfs/nrf)
add_subdirectory(nfs/amf)
add_subdirectory(nfs/smf)
add_subdirectory(nfs/udm)
add_subdirectory(nfs/udr)
add_subdirectory(nfs/ausf)
add_subdirectory(nfs/pcf)
add_subdirectory(nfs/nssf)
add_subdirectory(nfs/bsf)
add_subdirectory(nfs/nef)
add_subdirectory(nfs/scp)
add_subdirectory(nfs/eir)
add_subdirectory(nfs/smsf)
add_subdirectory(nfs/gmlc)
add_subdirectory(nfs/lmf)
add_subdirectory(nfs/nsacf)
add_subdirectory(nfs/upf)
add_subdirectory(nfs/chf)
add_subdirectory(nfs/nwdaf)
add_subdirectory(nfs/mfaf)
add_subdirectory(nfs/udsf)
add_subdirectory(nfs/akma-af)
add_subdirectory(nfs/nssaaf)
add_subdirectory(nfs/ucmf)
add_subdirectory(nfs/ees)
add_subdirectory(nfs/uae) # ADR-0972: the application enabler for drones
add_subdirectory(nfs/adaes) # ADR-1078: analytics of edge sites and applications
add_subdirectory(nfs/mbsmf)
add_subdirectory(nfs/mbsf) # ADR-1099: planned broadcasts of content providers, TS 26.502
add_subdirectory(nfs/mf) # ADR-1104: data channels of calls, TS 23.228 annex AC
add_subdirectory(nfs/smsrouter) # ADR-1106: TS 23.540 5.1.3
add_subdirectory(nfs/ipsmgw) # ADR-1106: TS 23.540 5.1.4
add_subdirectory(nfs/mbstf) # ADR-1098: files and streams of broadcasts, TS 26.502
add_subdirectory(nfs/msgin5g) # ADR-1107: messages between applications and devices, TS 29.538
add_subdirectory(nfs/msggw) # ADR-1107
add_subdirectory(nfs/mmtel) # ADR-1108: calls of applications, TS 29.392
add_subdirectory(nfs/seal) # ADR-1088: groups, profiles and service data of vertical applications
add_subdirectory(nfs/ecs) # ADR-1032: tells phones which edge enabler server to use
add_subdirectory(nfs/vae) # ADR-0978
add_subdirectory(nfs/adm) # ADR-0979
add_subdirectory(nfs/aiotf) # ADR-0981
add_subdirectory(nfs/nssms) # ADR-0935: network slice subnet management
add_subdirectory(nfs/nsms) # ADR-0936: network slice management
add_subdirectory(nfs/ddnmf)
add_subdirectory(nfs/cbcf)
add_subdirectory(nfs/gba-bsf)
add_subdirectory(nfs/nswof)
add_subdirectory(nfs/easdf)
add_subdirectory(nfs/dccf)
add_subdirectory(nfs/adrf)
add_subdirectory(nfs/li-mdf)
add_subdirectory(nfs/li-mdf3)
add_subdirectory(nfs/li-admf)
add_subdirectory(nfs/sepp)
add_subdirectory(nfs/aanf)
add_subdirectory(nfs/capif)
add_subdirectory(nfs/tsctsf)
add_subdirectory(nfs/hss)
add_subdirectory(nfs/scscf)
add_subdirectory(nfs/imsgwf)
add_subdirectory(nfs/imsas)
add_subdirectory(nfs/dcsf)
add_subdirectory(nfs/n3iwf)
add_subdirectory(nfs/tngf)
add_subdirectory(nfs/smsc)
add_subdirectory(nfs/mmsc)
add_subdirectory(nfs/icscf)
add_subdirectory(nfs/pcscf)
add_subdirectory(nfs/hello-nf)
add_subdirectory(bss/product-catalog)
add_subdirectory(bss/balance-management)
add_subdirectory(bss/subscriber-management)
add_subdirectory(bss/roaming-interconnect)
add_subdirectory(bss/node-config) # ADR-1022
add_subdirectory(bss/provisioning)
add_subdirectory(simulators/oam-pm) # ADR-0740: SIMULATED OAM PM source (TS 28.550/28.532)
add_subdirectory(tools/sbi-loadgen)
add_subdirectory(tools/mcp-server)
add_subdirectory(tools/cdr-traffic-gen)
add_subdirectory(tools/service-traffic-gen)
add_subdirectory(gui) # Phase 7 operator GUI backend-for-frontend + schema checks (ADR-0420)

if(5GC_BUILD_TESTS AND BUILD_TESTING)
    add_subdirectory(tests/integration)
    add_subdirectory(tests/conformance)
endif()

if(5GC_ENABLE_FUZZING)
    add_subdirectory(tests/fuzz)
endif()
