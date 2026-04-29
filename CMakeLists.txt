cmake_minimum_required(VERSION 3.15)

find_package(bouffalo_sdk REQUIRED HINTS $ENV{BL_SDK_BASE})

sdk_add_include_directories(.)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/bluetooth/blestack/src/include)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/bluetooth/blestack/src/include/bluetooth)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/bluetooth/blestack/src/include/drivers/bluetooth)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/bluetooth/blestack/src/common/include)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/bluetooth/blestack/src/port/include)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/bluetooth/blestack/src)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/bluetooth/blestack/src/host)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/bluetooth/btblecontroller/btble_inc)
sdk_add_include_directories(${BL_SDK_BASE}/components/net/lwip/lwip/src/include)
sdk_add_include_directories(${BL_SDK_BASE}/components/net/lwip/lwip/lwip-port)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/wifi6/fhost/include)
sdk_add_include_directories(${BL_SDK_BASE}/components/wireless/macsw/inc)
sdk_add_include_directories(${BL_SDK_BASE}/components/utils/async_event)

sdk_set_main_file(main.c)

project(bl616_rgb_blinky)
