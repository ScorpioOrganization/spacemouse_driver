find_package(GTest REQUIRED)
include(GoogleTest)

function(add_driver_test name)
    add_executable(${name} ${name}.cpp)
    target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/src ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(${name} PRIVATE spacemouse_driver GTest::gtest GTest::gtest_main ${HIDAPI_LIBRARIES})
    gtest_discover_tests(${name})
endfunction()

add_driver_test(driver_test)
add_driver_test(report_parser_test)
