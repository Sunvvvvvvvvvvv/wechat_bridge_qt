cmake_minimum_required(VERSION 3.16)
project(wechat_bridge_qt LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network)

qt_add_executable(wechat_bridge_qt WIN32
    src/main.cpp
    src/config.cpp src/config.h
    src/apppaths.cpp src/apppaths.h
    src/storage.cpp src/storage.h
    src/winutil.cpp src/winutil.h
    src/screenlayout.cpp src/screenlayout.h
    src/regionoverlay.cpp src/regionoverlay.h
    src/ocrengine.cpp src/ocrengine.h
    src/rapidocr.cpp src/rapidocr.h
    src/messageparser.cpp src/messageparser.h
    src/memorystore.cpp src/memorystore.h
    src/bridgecore.cpp src/bridgecore.h
    src/modelworker.cpp src/modelworker.h
    src/mainwindow.cpp src/mainwindow.h
    src/uihelpers.cpp src/uihelpers.h
    src/page_about.cpp
    src/page_chat.cpp
    src/page_log.cpp
    src/page_model.cpp
    src/page_run.cpp
)

target_include_directories(wechat_bridge_qt PRIVATE src)

# ---- 纯函数单元测试（可选）：-DWXBRIDGE_BUILD_TESTS=ON 时构建 test_pure ----
# 只编无界面依赖的源文件，验证差分/相似度/记忆合并这类最容易回归的核心逻辑
option(WXBRIDGE_BUILD_TESTS "构建纯函数单元测试" OFF)
if (WXBRIDGE_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    qt_add_executable(test_pure
        tests/test_pure.cpp
        src/config.cpp src/config.h
        src/apppaths.cpp src/apppaths.h
        src/storage.cpp src/storage.h
        src/messageparser.cpp src/messageparser.h
        src/memorystore.cpp src/memorystore.h
    )
    target_include_directories(test_pure PRIVATE src)
    target_link_libraries(test_pure PRIVATE Qt6::Test Qt6::Core)
    qt_add_resources(test_pure "configdefault"
        PREFIX "/"
        BASE "data"
        FILES data/config.json
    )
endif()

# 默认配置编进资源，运行时用 :/config.json 作为所有配置项的内置默认值
qt_add_resources(wechat_bridge_qt "configdefault"
    PREFIX "/"
    BASE "data"
    FILES data/config.json
)


# 程序图标编进可执行文件，运行时用 :/appicon.jpg
qt_add_resources(wechat_bridge_qt "appicon"
    PREFIX "/"
    BASE "src"
    FILES src/appicon.jpg
)

# 界面样式表编进资源，运行时用 :/style.qss
qt_add_resources(wechat_bridge_qt "uistyle"
    PREFIX "/"
    BASE "resources/ui"
    FILES resources/ui/style.qss resources/ui/check.svg
)

# 可选：存在 onnxruntime 头文件时启用 RapidOCR，缺少时自动回退系统 OCR
# 统一布局：resources/onnxruntime/{include,bin}
# 兼容旧布局：third_party/onnxruntime，或 NuGet 包解压目录
set(ONNXRUNTIME_ROOT "" CACHE PATH "onnxruntime 目录，留空自动探测")
set(ONNXRUNTIME_INCLUDE "")
set(ONNXRUNTIME_DLL "")
# NuGet 包同时包含多架构运行时，按目标架构选择
if (CMAKE_SYSTEM_PROCESSOR MATCHES "^(ARM64|arm64|aarch64)$")
    set(ONNXRUNTIME_ARCH "win-arm64")
else()
    set(ONNXRUNTIME_ARCH "win-x64")
endif()
if (NOT ONNXRUNTIME_ROOT)
    if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/onnxruntime/include/onnxruntime_c_api.h")
        set(ONNXRUNTIME_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/resources/onnxruntime")
    elseif (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime/include/onnxruntime_c_api.h")
        set(ONNXRUNTIME_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/third_party/onnxruntime")
    elseif (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/microsoft.ml.onnxruntime.1.32.0/build/native/include/onnxruntime_c_api.h")
        set(ONNXRUNTIME_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/microsoft.ml.onnxruntime.1.32.0")
    endif()
endif()
if (ONNXRUNTIME_ROOT)
    if (EXISTS "${ONNXRUNTIME_ROOT}/include/onnxruntime_c_api.h")
        set(ONNXRUNTIME_INCLUDE "${ONNXRUNTIME_ROOT}/include")
    elseif (EXISTS "${ONNXRUNTIME_ROOT}/build/native/include/onnxruntime_c_api.h")
        set(ONNXRUNTIME_INCLUDE "${ONNXRUNTIME_ROOT}/build/native/include")
    endif()
    if (EXISTS "${ONNXRUNTIME_ROOT}/bin/onnxruntime.dll")
        set(ONNXRUNTIME_DLL "${ONNXRUNTIME_ROOT}/bin/onnxruntime.dll")
    elseif (EXISTS "${ONNXRUNTIME_ROOT}/runtimes/${ONNXRUNTIME_ARCH}/native/onnxruntime.dll")
        set(ONNXRUNTIME_DLL "${ONNXRUNTIME_ROOT}/runtimes/${ONNXRUNTIME_ARCH}/native/onnxruntime.dll")
    endif()
endif()
if (ONNXRUNTIME_INCLUDE)
    target_include_directories(wechat_bridge_qt PRIVATE "${ONNXRUNTIME_INCLUDE}")
    message(STATUS "RapidOCR 已启用：${ONNXRUNTIME_INCLUDE}")
else()
    message(STATUS "未找到 onnxruntime_c_api.h，OCR 使用系统引擎")
endif()

target_link_libraries(wechat_bridge_qt PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Network)
target_compile_definitions(wechat_bridge_qt PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
if (MSVC)
    target_compile_options(wechat_bridge_qt PRIVATE /utf-8 /W3 /permissive-)
else()
    target_compile_options(wechat_bridge_qt PRIVATE -finput-charset=UTF-8)
endif()

# 构建后把模型与 onnxruntime.dll 复制到可执行文件旁
# OCR 模型统一放在 resources/models
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/models")
    set (OCR_MODELS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/resources/models")
elseif (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/models")
    set (OCR_MODELS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/models")
endif()
if (OCR_MODELS_DIR)
    add_custom_command(TARGET wechat_bridge_qt POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${OCR_MODELS_DIR}"
                "$<TARGET_FILE_DIR:wechat_bridge_qt>/models")
endif()
if (ONNXRUNTIME_DLL)
    add_custom_command(TARGET wechat_bridge_qt POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ONNXRUNTIME_DLL}"
                "$<TARGET_FILE_DIR:wechat_bridge_qt>/onnxruntime.dll")
endif()

# 构建后把 data/ 里的配置与记忆作为种子补到可执行文件旁：
# 只补缺失的文件，不覆盖运行期已经写过的 config.json / memory
if (EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/data")
    add_custom_command(TARGET wechat_bridge_qt POST_BUILD
        COMMAND ${CMAKE_COMMAND}
                "-DSRC=${CMAKE_CURRENT_SOURCE_DIR}/data"
                "-DDST=$<TARGET_FILE_DIR:wechat_bridge_qt>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/SeedData.cmake")
endif()
