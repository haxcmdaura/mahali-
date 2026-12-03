find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Test)
# The Android build compiles android_backend.cpp for the test target too, and
# Q_OS_ANDROID enables its QVideoSink fallback. Desktop kits without the
# Multimedia development files simply compile that branch out.
find_package(Qt${QT_VERSION_MAJOR} QUIET COMPONENTS Multimedia)

add_executable(tst_smoke tst_smoke.cpp)
target_link_libraries(tst_smoke
    PRIVATE
        mahali-core
        mahali-data
        mahali-network
        mahali-ui
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME smoke COMMAND tst_smoke)

add_executable(tst_data tst_data.cpp)
target_link_libraries(tst_data
    PRIVATE
        mahali-data
        mahali-network
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Widgets)
target_compile_definitions(tst_data PRIVATE
    MAHALI_TEST_FIXTURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

add_test(NAME data COMMAND tst_data)

add_executable(tst_backup tst_backup.cpp)
target_link_libraries(tst_backup
    PRIVATE
        mahali-data
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME backup COMMAND tst_backup)

add_executable(tst_purchase_service tst_purchase_service.cpp)
target_link_libraries(tst_purchase_service
    PRIVATE
        mahali-core
        mahali-data
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME purchase_service COMMAND tst_purchase_service)

add_executable(tst_payment_service tst_payment_service.cpp)
target_link_libraries(tst_payment_service
    PRIVATE
        mahali-core
        mahali-data
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME payment_service COMMAND tst_payment_service)

add_executable(tst_return_service tst_return_service.cpp)
target_link_libraries(tst_return_service
    PRIVATE
        mahali-core
        mahali-data
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME return_service COMMAND tst_return_service)

add_executable(tst_supplier_report tst_supplier_report.cpp)
target_link_libraries(tst_supplier_report
    PRIVATE
        mahali-core
        mahali-data
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME supplier_report COMMAND tst_supplier_report)

add_executable(tst_daily_report tst_daily_report.cpp)
target_link_libraries(tst_daily_report
    PRIVATE
        mahali-core
        mahali-data
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME daily_report COMMAND tst_daily_report)


add_executable(tst_device tst_device.cpp)
target_link_libraries(tst_device
    PRIVATE
        mahali-core
        mahali-data
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME device COMMAND tst_device)

add_executable(tst_coordinator tst_coordinator.cpp)
target_link_libraries(tst_coordinator
    PRIVATE
        mahali-core
        mahali-data
        mahali-network
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME coordinator COMMAND tst_coordinator)

add_executable(tst_finance tst_finance.cpp)
target_link_libraries(tst_finance
    PRIVATE
        mahali-core
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME finance COMMAND tst_finance)

add_executable(tst_product_name_matcher tst_product_name_matcher.cpp)
target_link_libraries(tst_product_name_matcher
    PRIVATE
        mahali-core
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME product_name_matcher COMMAND tst_product_name_matcher)

add_executable(tst_product_cleanup tst_product_cleanup.cpp)
target_link_libraries(tst_product_cleanup
    PRIVATE
        mahali-core
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME product_cleanup COMMAND tst_product_cleanup)

add_executable(tst_sync tst_sync.cpp)
target_link_libraries(tst_sync
    PRIVATE
        mahali-core
        mahali-network
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME sync COMMAND tst_sync)

add_executable(tst_sync_server tst_sync_server.cpp)
target_link_libraries(tst_sync_server
    PRIVATE
        mahali-core
        mahali-data
        mahali-network
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME sync_server COMMAND tst_sync_server)

add_executable(tst_scheduler tst_scheduler.cpp)
target_link_libraries(tst_scheduler
    PRIVATE
        mahali-core
        mahali-data
        mahali-network
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME scheduler COMMAND tst_scheduler)

add_executable(tst_ui tst_ui.cpp)
target_link_libraries(tst_ui
    PRIVATE
        mahali-ui
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME ui COMMAND tst_ui)

add_executable(tst_sync_client tst_sync_client.cpp)
target_link_libraries(tst_sync_client
    PRIVATE
        mahali-core
        mahali-data
        mahali-network
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME sync_client COMMAND tst_sync_client)

add_executable(tst_update tst_update.cpp)
target_link_libraries(tst_update
    PRIVATE
        mahali-core
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Test)

add_test(NAME update COMMAND tst_update)

add_executable(tst_android_backend
    tst_android_backend.cpp
    ${CMAKE_SOURCE_DIR}/apps/android/android_backend.cpp
    ${CMAKE_SOURCE_DIR}/apps/android/android_backend.h)
target_include_directories(tst_android_backend
    PRIVATE
        ${CMAKE_SOURCE_DIR}/apps/android)
target_link_libraries(tst_android_backend
    PRIVATE
        mahali-core
        mahali-data
        mahali-network
        Qt${QT_VERSION_MAJOR}::Test
        Qt${QT_VERSION_MAJOR}::Network
        Qt${QT_VERSION_MAJOR}::Gui)
if(TARGET Qt${QT_VERSION_MAJOR}::Multimedia)
    target_link_libraries(tst_android_backend PRIVATE Qt${QT_VERSION_MAJOR}::Multimedia)
endif()
if(ANDROID)
    # The Android test target compiles the real backend, including its
    # Bluetooth printer and ZXing scanner branches. Resolve Bluetooth in this
    # directory too (Qt imported targets are directory-scoped) and link the
    # same optional modules the phone target uses so a Qt Creator "build all"
    # succeeds.
    find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Bluetooth)
    target_link_libraries(tst_android_backend PRIVATE Qt${QT_VERSION_MAJOR}::Bluetooth)
    if(TARGET ZXing::ZXing)
        target_link_libraries(tst_android_backend PRIVATE ZXing::ZXing)
    endif()
endif()
add_test(NAME android_backend COMMAND tst_android_backend)
