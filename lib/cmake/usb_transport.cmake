# The Pico SDK uses the rp2040 USB port for both RP2040 and RP2350.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(CORE_USB_SOURCE "${PICO_TINYUSB_PATH}/src")
set(CORE_USB_OVERLAY "${CMAKE_CURRENT_BINARY_DIR}/core-usb")
execute_process(COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_LIST_DIR}/../../scripts/patch_usb_transport.py"
    "${CORE_USB_SOURCE}" "${CORE_USB_OVERLAY}"
    RESULT_VARIABLE CORE_USB_PATCH_RESULT)
if(NOT CORE_USB_PATCH_RESULT EQUAL 0)
    message(FATAL_ERROR "TinyUSB transport overlay failed; review the pinned upstream layout")
endif()
get_target_property(CORE_USB_SOURCES tinyusb_device_base INTERFACE_SOURCES)
foreach(CORE_USB_FILE IN ITEMS portable/raspberrypi/rp2040/dcd_rp2040.c device/usbd.c)
    set(CORE_USB_ORIGINAL "${CORE_USB_SOURCE}/${CORE_USB_FILE}")
    set(CORE_USB_MATCHES "${CORE_USB_SOURCES}")
    list(FILTER CORE_USB_MATCHES INCLUDE REGEX "${CORE_USB_FILE}$")
    list(LENGTH CORE_USB_MATCHES CORE_USB_COUNT)
    if(NOT CORE_USB_COUNT EQUAL 1 OR NOT CORE_USB_ORIGINAL IN_LIST CORE_USB_SOURCES)
        message(FATAL_ERROR "Expected exactly one TinyUSB source: ${CORE_USB_ORIGINAL}")
    endif()
    get_filename_component(CORE_USB_NAME "${CORE_USB_FILE}" NAME)
    list(FIND CORE_USB_SOURCES "${CORE_USB_ORIGINAL}" CORE_USB_INDEX)
    list(REMOVE_AT CORE_USB_SOURCES ${CORE_USB_INDEX})
    list(INSERT CORE_USB_SOURCES ${CORE_USB_INDEX} "${CORE_USB_OVERLAY}/${CORE_USB_NAME}")
endforeach()
set_property(TARGET tinyusb_device_base PROPERTY INTERFACE_SOURCES "${CORE_USB_SOURCES}")
target_include_directories(tinyusb_device_base INTERFACE
    "${CORE_USB_SOURCE}/portable/raspberrypi/rp2040" "${CORE_USB_SOURCE}/device")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_LIST_DIR}/../../scripts/patch_usb_transport.py"
    "${CORE_USB_SOURCE}/portable/raspberrypi/rp2040/dcd_rp2040.c"
    "${CORE_USB_SOURCE}/device/usbd.c")
