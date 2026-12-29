# 总验收用的软件，见 acceptance.cpp。平时不编，由 tools/check_before_pr.py 编。
# 直接用主程序编好的目标文件，只把 main.cpp 换掉，所以测的就是正式代码
add_executable(imeaudio_acceptance EXCLUDE_FROM_ALL acceptance.cpp
    "$<FILTER:$<TARGET_OBJECTS:ImeAudio>,EXCLUDE,/app/main\\.cpp>")
add_dependencies(imeaudio_acceptance ImeAudio ime_engine)
target_include_directories(imeaudio_acceptance PRIVATE $<TARGET_PROPERTY:ImeAudio,INCLUDE_DIRECTORIES>)
target_compile_definitions(imeaudio_acceptance PRIVATE $<TARGET_PROPERTY:ImeAudio,COMPILE_DEFINITIONS>)
target_link_libraries(imeaudio_acceptance PRIVATE $<TARGET_PROPERTY:ImeAudio,LINK_LIBRARIES>)
set_target_properties(imeaudio_acceptance PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}" AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
