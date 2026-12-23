# The WebRTC of the direct channel (third_party/rtc, tools/third_party_rtc.py): devui_rtc, static, only the DataChannel.
enable_language(CXX)
set(rtc ${CMAKE_CURRENT_LIST_DIR}/rtc)
file(GLOB_RECURSE rtc_cxx CONFIGURE_DEPENDS ${rtc}/libdatachannel/*.cpp)
file(GLOB_RECURSE rtc_c CONFIGURE_DEPENDS ${rtc}/libjuice/src/*.c ${rtc}/usrsctp/usrsctplib/*.c)
add_library(devui_rtc STATIC ${rtc_cxx} ${rtc_c})
set_target_properties(devui_rtc PROPERTIES CXX_STANDARD 17 CXX_EXTENSIONS OFF CXX_VISIBILITY_PRESET hidden C_VISIBILITY_PRESET hidden
                      VISIBILITY_INLINES_HIDDEN ON POSITION_INDEPENDENT_CODE ON)
target_include_directories(devui_rtc SYSTEM PUBLIC ${rtc}/libdatachannel/include)
target_include_directories(devui_rtc PRIVATE ${rtc}/libdatachannel/include/rtc ${rtc}/libdatachannel/src ${rtc}/libjuice/include
                           ${rtc}/libjuice/include/juice ${rtc}/libjuice/src ${rtc}/usrsctp/usrsctplib ${rtc}/plog/include)
target_compile_definitions(devui_rtc PUBLIC RTC_STATIC RTC_ENABLE_MEDIA=0 RTC_ENABLE_WEBSOCKET=0
                           PRIVATE RTC_EXPORTS USE_GNUTLS=0 USE_MBEDTLS=0 USE_NICE=0 RTC_SYSTEM_JUICE=0 JUICE_STATIC NO_SERVER USE_NETTLE=0
                                   __Userspace__ SCTP_SIMPLE_ALLOCATOR SCTP_PROCESS_LEVEL_LOCKS)
target_link_libraries(devui_rtc PUBLIC OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
if(WIN32)
    target_compile_definitions(devui_rtc PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_link_libraries(devui_rtc PUBLIC ws2_32 iphlpapi bcrypt crypt32)
else()
    target_compile_definitions(devui_rtc PRIVATE _GNU_SOURCE "SCTP_STDINT_INCLUDE=<stdint.h>")
endif()
# code of others, compiled as it comes: its warnings are theirs
target_compile_options(devui_rtc PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/w,-w>)
# libjuice calls its hashes by a pointer with void * in place of their own type, which clang's sanitizer stops at
target_compile_options(devui_rtc PRIVATE $<$<OR:$<C_COMPILER_ID:Clang>,$<C_COMPILER_ID:AppleClang>>:-fno-sanitize=function>)
