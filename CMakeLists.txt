cmake_minimum_required(VERSION 3.16)
project(qgame LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 核心库：轻量 JSON + 墙棋内核 + 网络传输层（standalone asio）+ 服务端 / 客户端会话。
# 不依赖 Qt，之后 QML 界面另建目标链接本库。
add_library(qgame_core STATIC
  src/common/json.cpp
  src/game/quoridor.cpp
  src/net/asio_impl.cpp
  src/server/game_server.cpp
  src/client/game_session.cpp
)
target_include_directories(qgame_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

# 只有 asio_impl.cpp 能看见 standalone asio 头文件：asio 模板只在这个 TU 展开一次，
# 其余源文件只包含 net/net.hpp，编译快很多。
set_source_files_properties(src/net/asio_impl.cpp PROPERTIES
  INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/include"
  COMPILE_DEFINITIONS "ASIO_STANDALONE;_WIN32_WINNT=0x0601"
)
if(WIN32)
  target_link_libraries(qgame_core PRIVATE ws2_32 mswsock)
endif()

# 第三方墙棋引擎（MIT，scascino404/quoridor）：纯 C89 规则库 + alpha-beta AI（pthread）。
# 只取规则与搜索模块，SDL 前端不使用。
add_library(qr_engine STATIC
  third_party/quoridor/src/quoridor.c
  third_party/quoridor/src/ai.c
  third_party/quoridor/src/atomics.c
)
target_include_directories(qr_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/quoridor/src)
target_compile_options(qr_engine PRIVATE -pthread)
if(WIN32)
  target_link_libraries(qr_engine PUBLIC -pthread)
else()
  target_link_libraries(qr_engine PUBLIC pthread)
endif()

# gorisanson/quoridor-ai（MIT）的 C++ 直译：启发式 MCTS，进程内调用，无 Node 依赖。
# 支持跨步搜索树复用与根并行多线程（std::thread）。
find_package(Threads REQUIRED)
add_library(qr_mcts STATIC
  third_party/quoridor-ai/quoridor_ai.cpp
)
target_include_directories(qr_mcts PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party/quoridor-ai)
target_link_libraries(qr_mcts PUBLIC Threads::Threads)

enable_testing()

add_executable(test_ai_adapter tests/test_ai_adapter.cpp src/ui/ai_adapter.cpp)
target_include_directories(test_ai_adapter PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(test_ai_adapter PRIVATE qgame_core qr_engine qr_mcts Qt6::Core)
add_test(NAME test_ai_adapter COMMAND test_ai_adapter)

add_executable(test_kernel tests/test_kernel.cpp)
target_link_libraries(test_kernel PRIVATE qgame_core)
add_test(NAME test_kernel COMMAND test_kernel)

add_executable(test_session tests/test_session.cpp)
target_link_libraries(test_session PRIVATE qgame_core)
add_test(NAME test_session COMMAND test_session)

# 独立服务器：qgame_server.exe [端口]，默认监听 9000
add_executable(qgame_server src/server/main.cpp)
target_link_libraries(qgame_server PRIVATE qgame_core)
if(WIN32)
  target_link_libraries(qgame_server PRIVATE iphlpapi)
  target_compile_definitions(qgame_server PRIVATE _WIN32_WINNT=0x0601)
endif()

# Qt Quick 桌面客户端：只有找到 Qt6 Quick 才构建（用 -DCMAKE_PREFIX_PATH=<Qt/6.x/mingw_64> 指定）。
option(QGAME_BUILD_UI "Build the Qt Quick desktop client (qgame_ui)" ON)
if(QGAME_BUILD_UI)
  find_package(Qt6 QUIET COMPONENTS Quick)
  if(TARGET Qt6::Quick)
    qt_standard_project_setup()  # 打开 AUTOMOC 等 Qt 默认设置（GameBridge 的 Q_OBJECT 需要 moc）
    qt_add_executable(qgame_ui
      src/ui/main.cpp
      src/ui/game_bridge.hpp
      src/ui/game_bridge.cpp
      src/ui/ai_adapter.hpp
      src/ui/ai_adapter.cpp
    )
    # QML 打进 qrc（前缀 /ui），所以可以单文件分发；exe 旁不放 qml 源文件也能跑。
    qt_add_resources(qgame_ui "qgame_qml"
      PREFIX "/ui"
      BASE "ui"
      FILES
        ui/Main.qml
        ui/LobbyView.qml
        ui/GameView.qml
        ui/BoardView.qml
        ui/Pawn.qml
        ui/UiButton.qml
        ui/SettingsDialog.qml
        ui/CreateRoomDialog.qml
    )
    target_link_libraries(qgame_ui PRIVATE qgame_core qr_engine qr_mcts Qt6::Quick)
    # Windows GUI 子系统：双击不弹出黑色控制台窗口（无控制台可跟随界面）。
    set_target_properties(qgame_ui PROPERTIES WIN32_EXECUTABLE TRUE MACOSX_BUNDLE FALSE)

    # 界面集成测试（Qt Test）：真实服务器 + 桥接层 + Main.qml，键盘/鼠标驱动棋盘并截图。
    find_package(Qt6 QUIET COMPONENTS Test)
    if(TARGET Qt6::Test)
      qt_add_executable(test_ui
        tests/test_ui.cpp
        src/ui/game_bridge.hpp
        src/ui/game_bridge.cpp
        src/ui/ai_adapter.hpp
        src/ui/ai_adapter.cpp
      )
      qt_add_resources(test_ui "qgame_qml_test"
        PREFIX "/ui"
        BASE "ui"
        FILES
          ui/Main.qml
          ui/LobbyView.qml
          ui/GameView.qml
          ui/BoardView.qml
          ui/Pawn.qml
          ui/UiButton.qml
          ui/SettingsDialog.qml
          ui/CreateRoomDialog.qml
      )
      target_include_directories(test_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
      target_link_libraries(test_ui PRIVATE qgame_core qr_engine qr_mcts Qt6::Quick Qt6::Test)
      set_target_properties(test_ui PROPERTIES WIN32_EXECUTABLE FALSE MACOSX_BUNDLE FALSE)
      add_test(NAME test_ui COMMAND test_ui)
      # 离屏 + 软件渲染即可跑通（无需真实显示器）；把 Qt 的 bin 目录加到 PATH，
      # 这样 ctest 启动 test_ui.exe 时能找到 Qt DLL / 平台插件 / QML 模块。
      get_target_property(_qgame_qt_core Qt6::Core IMPORTED_LOCATION_RELEASE)
      if(NOT _qgame_qt_core)
        get_target_property(_qgame_qt_core Qt6::Core IMPORTED_LOCATION)
      endif()
      get_filename_component(_qgame_qt_bin "${_qgame_qt_core}" DIRECTORY)
      set_tests_properties(test_ui PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${_qgame_qt_bin}"
      )
    endif()
  else()
    message(STATUS "Qt6 Quick not found: qgame_ui 目标已跳过（配置时加 -DCMAKE_PREFIX_PATH=<Qt/6.x/mingw_64> 可构建）")
  endif()
endif()
