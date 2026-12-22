FetchContent_Declare(
  arduinojson
  GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git
  GIT_TAG v7.4.2
)
FetchContent_MakeAvailable(arduinojson)

find_package(Python3 COMPONENTS Interpreter REQUIRED)
foreach(check framing sync)
  add_test(NAME UsbProgress_${check}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_usb_progress_${check}.py
      --arduinojson ${arduinojson_SOURCE_DIR}/src)
endforeach()
