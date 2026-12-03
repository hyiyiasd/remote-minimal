cmake_minimum_required(VERSION 3.21)
project(RemoteMinimalQt LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "Remote Minimal uses Windows Media Foundation for video.")
endif()

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

add_executable(ClientQt WIN32
    main.cpp
    app.rc app.qrc
    DeviceStore.cpp DeviceStore.h
    ConnectionProbe.cpp ConnectionProbe.h
    MainWindow.cpp MainWindow.h WindowSizing.h
    MonitorWindow.cpp MonitorWindow.h
    PairingDialog.cpp PairingDialog.h
    SecretStore.cpp SecretStore.h
    AliDdns.cpp AliDdns.h
    FileTransferDialog.cpp FileTransferDialog.h
    ShortRequest.cpp ShortRequest.h
    SecureSocket.cpp SecureSocket.h
    RemoteView.cpp RemoteView.h
    ../WatchSession.cpp ../WatchSession.h
    ../../Common/H264Codec.cpp ../../Common/H264Codec.h
)
target_compile_features(ClientQt PRIVATE cxx_std_17)
target_include_directories(ClientQt PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(ClientQt PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
if(MSVC)
    target_compile_options(ClientQt PRIVATE /utf-8)
endif()
target_link_libraries(ClientQt PRIVATE Qt6::Widgets Qt6::Network ws2_32 mfplat mfuuid wmcodecdspuuid ole32 strmiids crypt32 iphlpapi)

option(REMOTE_MINIMAL_BUILD_CHECKS "Build focused authentication and DDNS checks" OFF)
if(REMOTE_MINIMAL_BUILD_CHECKS)
    add_executable(CoreChecks tests/CoreChecks.cpp AliDdns.cpp DeviceStore.cpp SecretStore.cpp
        PairingDialog.cpp ShortRequest.cpp SecureSocket.cpp ../WatchSession.cpp ../../Common/H264Codec.cpp)
    target_include_directories(CoreChecks PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_features(CoreChecks PRIVATE cxx_std_17)
    target_compile_definitions(CoreChecks PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
    target_link_libraries(CoreChecks PRIVATE Qt6::Widgets Qt6::Network ws2_32 mfplat mfuuid wmcodecdspuuid ole32 strmiids crypt32 iphlpapi)
endif()
