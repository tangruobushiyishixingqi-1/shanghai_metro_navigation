cmake_minimum_required(VERSION 3.20)
project(SubwayNavigation LANGUAGES CXX)

# 优先使用用户已配置的 Qt；本机的 Anaconda Qt 作为 macOS 回退路径。
find_package(QT NAMES Qt6 Qt5 QUIET COMPONENTS Widgets)
if(NOT QT_FOUND AND APPLE AND EXISTS "/opt/anaconda3/lib/cmake/Qt5/Qt5Config.cmake")
    list(PREPEND CMAKE_PREFIX_PATH "/opt/anaconda3")
endif()
find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)

add_executable(metro_navigation
    main.cpp
    draw_network.cpp
    set_station.cpp
    add_station.cpp
    add_line.cpp
    route_options.cpp
    count_shortest_stations.cpp
    count_shortest_transfer.cpp
    metro_data.h
)
set_target_properties(metro_navigation PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    POSITION_INDEPENDENT_CODE ON
)
target_link_libraries(metro_navigation PRIVATE Qt${QT_VERSION_MAJOR}::Widgets)

# 原头文件使用 GB18030 注释，保留其编码，仅关闭 Clang 对该注释的警告。
target_compile_options(metro_navigation PRIVATE
    $<$<CXX_COMPILER_ID:Clang,AppleClang>:-Wno-invalid-utf8>
    $<$<CXX_COMPILER_ID:MSVC>:/utf-8>
)

set(subway_runtime_files "${CMAKE_CURRENT_SOURCE_DIR}/metro_network.json")

# 记录所选 Qt 的插件路径，使 CLion 运行时无需额外设置插件环境变量。
if(TARGET Qt${QT_VERSION_MAJOR}::qmake AND NOT CMAKE_CROSSCOMPILING)
    get_target_property(subway_qmake Qt${QT_VERSION_MAJOR}::qmake IMPORTED_LOCATION)
    if(subway_qmake AND EXISTS "${subway_qmake}")
        execute_process(
            COMMAND "${subway_qmake}" -query
            RESULT_VARIABLE subway_qmake_result
            OUTPUT_VARIABLE subway_qmake_info
            ERROR_QUIET
        )
        if(subway_qmake_result EQUAL 0)
            string(REGEX MATCH "QT_INSTALL_PREFIX:([^\r\n]+)" subway_prefix_match "${subway_qmake_info}")
            set(subway_qt_prefix "${CMAKE_MATCH_1}")
            string(REGEX MATCH "QT_INSTALL_PLUGINS:([^\r\n]+)" subway_plugins_match "${subway_qmake_info}")
            set(subway_qt_plugins "${CMAKE_MATCH_1}")
            if(IS_DIRECTORY "${subway_qt_prefix}" AND IS_DIRECTORY "${subway_qt_plugins}")
                file(TO_CMAKE_PATH "${subway_qt_prefix}" subway_qt_prefix)
                file(TO_CMAKE_PATH "${subway_qt_plugins}" subway_qt_plugins)
                file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/runtime/qt.conf"
                    CONTENT "[Paths]\nPrefix=${subway_qt_prefix}\nPlugins=${subway_qt_plugins}\n")
                list(APPEND subway_runtime_files "${CMAKE_CURRENT_BINARY_DIR}/runtime/qt.conf")
            endif()
        endif()
    endif()
endif()

# 每次构建同步运行数据，包含只有 JSON 改变、程序无需重新链接的情况。
add_custom_target(metro_navigation_data
    COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:metro_navigation>"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
        ${subway_runtime_files} "$<TARGET_FILE_DIR:metro_navigation>"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/metro_network.json"
    VERBATIM
)
add_dependencies(metro_navigation metro_navigation_data)
