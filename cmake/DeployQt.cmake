# 把 Qt 运行时依赖（DLL / 插件）部署到可执行文件旁，让构建产物开箱即用。
# Linux 打包由 CI 的 linuxdeploy 负责，这里不处理。

option(IMEAUDIO_DEPLOY_QT "Windows: run windeployqt after building ImeAudio" ON)

# 开发构建与发布暂存目录共用同一组参数，保证测到的布局就是发出去的布局：
# Qt 插件收进 <exe 目录>/plugins（配合 qt.conf），exe 旁不再散落 platforms/styles/tls 等十几个目录；
# --plugindir 的相对路径按当前工作目录解析而不是 exe 目录，所以调用处必须传绝对路径。
# 其余参数：
#   --no-translations          Qt 自带的 qt_xx.qm 没人加载，程序翻译走内嵌的 :/i18n/*.qm
#   --no-opengl-sw 等          软件 OpenGL(20MB)、D3D/DXC 编译器(18MB)：程序只用 Widgets，不需要
#   --no-quick-import          不部署 qml/ 目录（代码里没有 QML）
#   --skip-plugin-types generic 触摸输入插件，桌面输入法用不到
set(IMEAUDIO_WINDEPLOYQT_ARGS
    --no-translations
    --no-opengl-sw
    --no-system-d3d-compiler
    --no-system-dxc-compiler
    --no-quick-import
    --skip-plugin-types generic,qmltooling
)
set(IMEAUDIO_WINDOWS_QT_CONF "${CMAKE_SOURCE_DIR}/resources/deployment/windows/qt.conf")

# 优先用 Qt 导出的工具 target，缺失时再按 Qt 标准目录布局（<prefix>/lib/cmake/Qt6 → <prefix>/bin）查找
function(_imeaudio_find_qt_tool out_var tool_name)
    set(_target "Qt6::${tool_name}")
    if(TARGET ${_target})
        get_target_property(_path ${_target} IMPORTED_LOCATION)
    endif()
    if(NOT _path)
        find_program(_path ${tool_name} HINTS "${Qt6_DIR}/../../../bin")
    endif()
    set(${out_var} "${_path}" PARENT_SCOPE)
endfunction()

# imeaudio_deploy_qt(<target>)
#   Windows：构建后自动执行 windeployqt（与 CI 打包使用同一组参数）
#   macOS  ：提供 deploy_macos 目标（不在默认构建内），见下方说明
function(imeaudio_deploy_qt target)
    if(WIN32 AND IMEAUDIO_DEPLOY_QT)
        _imeaudio_find_qt_tool(_windeployqt windeployqt)
        if(NOT _windeployqt)
            message(WARNING "windeployqt not found, skip Qt deployment for ${target}")
            return()
        endif()

        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND "${_windeployqt}"
                $<IF:$<CONFIG:Debug>,--debug,--release>
                $<$<NOT:$<CONFIG:Debug>>:--compiler-runtime>
                ${IMEAUDIO_WINDEPLOYQT_ARGS}
                --plugindir "$<TARGET_FILE_DIR:${target}>/plugins"
                # 仅开发构建：单元测试用 offscreen 平台插件。qt.conf 把插件目录改成了 plugins/，
                # Qt 安装目录里的 qoffscreen 就不再被搜到，测试程序会在建 QApplication 时静默退出
                --include-plugins qoffscreen
                "$<TARGET_FILE:${target}>"
            # qt.conf 让 Qt 去 plugins/ 找插件
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${IMEAUDIO_WINDOWS_QT_CONF}" "$<TARGET_FILE_DIR:${target}>/qt.conf"
            COMMENT "Deploying Qt runtime for ${target} (windeployqt)..."
            VERBATIM
        )
    elseif(APPLE)
        _imeaudio_find_qt_tool(_macdeployqt macdeployqt)
        if(NOT _macdeployqt)
            message(WARNING "macdeployqt not found, deploy_macos target is unavailable")
            return()
        endif()

        # 不挂到 POST_BUILD：macdeployqt 会改写二进制使链接器签名失效，每次开发构建都跑既慢又会让
        # TCC 授权对不上；发布时按需执行 `cmake --build build --target deploy_macos`，
        # 之后仍须重新 codesign（见 release.yml）。
        add_custom_target(deploy_macos
            COMMAND "${_macdeployqt}" "$<TARGET_BUNDLE_DIR:${target}>" "-executable=$<TARGET_BUNDLE_DIR:${target}>/Contents/MacOS/ime_engine"
            DEPENDS ${target}
            COMMENT "Deploying Qt frameworks into ${target}.app (macdeployqt)..."
            VERBATIM
        )
    endif()
endfunction()
