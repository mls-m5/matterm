if(BUILD_TESTING)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/mls-unit-test/test_main.cpp")
        message(FATAL_ERROR "Run git submodule update --init to fetch mls-unit-test, or configure with -DBUILD_TESTING=OFF.")
    endif()

    # The unit test runner (main) is compiled once; every test links it.
    add_library(mls_unit_test_main STATIC mls-unit-test/test_main.cpp)
    target_compile_features(mls_unit_test_main PRIVATE cxx_std_17)

    add_executable(cellgridview_test
        cellgridview_test.cpp
    )
    target_link_libraries(cellgridview_test PRIVATE mls_unit_test_main)
    target_compile_features(cellgridview_test PRIVATE cxx_std_17)
    target_include_directories(cellgridview_test PRIVATE ../src/core)
    add_test(NAME cell_grid_view COMMAND cellgridview_test)

    add_executable(cellbuffer_test
        cellbuffer_test.cpp
    )
    target_link_libraries(cellbuffer_test PRIVATE mls_unit_test_main)
    target_link_libraries(cellbuffer_test PRIVATE cellbuffer)
    add_test(NAME cell_buffer COMMAND cellbuffer_test)

    add_executable(terminalmemory_test
        terminalmemory_test.cpp
    )
    target_link_libraries(terminalmemory_test PRIVATE mls_unit_test_main)
    target_link_libraries(terminalmemory_test PRIVATE terminalmemory)
    add_test(NAME terminal_memory COMMAND terminalmemory_test)

    add_executable(terminalmodel_test
        terminalmodel_test.cpp
    )
    target_link_libraries(terminalmodel_test PRIVATE mls_unit_test_main)
    target_link_libraries(terminalmodel_test PRIVATE matterm::terminal)
    add_test(NAME terminal_model COMMAND terminalmodel_test)

    add_executable(terminalreflow_test
        terminalreflow_test.cpp
    )
    target_link_libraries(terminalreflow_test PRIVATE mls_unit_test_main)
    target_link_libraries(terminalreflow_test PRIVATE matterm::terminal)
    target_include_directories(terminalreflow_test PRIVATE ${PROJECT_SOURCE_DIR}/src/terminal)
    add_test(NAME terminal_reflow COMMAND terminalreflow_test)

    add_executable(utf8decoder_test
        utf8decoder_test.cpp
    )
    target_link_libraries(utf8decoder_test PRIVATE mls_unit_test_main)
    target_link_libraries(utf8decoder_test PRIVATE matterm::utf8)
    add_test(NAME utf8_decoder COMMAND utf8decoder_test)

    add_executable(vtparser_test
        vtparser_test.cpp
    )
    target_link_libraries(vtparser_test PRIVATE mls_unit_test_main)
    target_link_libraries(vtparser_test PRIVATE matterm::vt)
    add_test(NAME vt_parser COMMAND vtparser_test)

    add_executable(terminaloperations_test terminaloperations_test.cpp)
    target_link_libraries(terminaloperations_test PRIVATE mls_unit_test_main)
    target_link_libraries(terminaloperations_test PRIVATE matterm::vt)
    add_test(NAME terminal_operations COMMAND terminaloperations_test)

    add_executable(urllink_test urllink_test.cpp)
    target_link_libraries(urllink_test PRIVATE mls_unit_test_main)
    target_include_directories(urllink_test PRIVATE ../src/frontend)
    target_link_libraries(urllink_test PRIVATE matterm::terminal)
    add_test(NAME url_link COMMAND urllink_test)

    add_executable(cellhit_test cellhit_test.cpp)
    target_link_libraries(cellhit_test PRIVATE mls_unit_test_main)
    target_include_directories(cellhit_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(cellhit_test PRIVATE matterm::terminal matterm::vt)
    add_test(NAME cell_hit COMMAND cellhit_test)

    foreach(name panetree workspace prefixkeys)
        add_executable(${name}_test ${name}_test.cpp)
        target_link_libraries(${name}_test PRIVATE mls_unit_test_main)
        target_include_directories(${name}_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        add_test(NAME ${name} COMMAND ${name}_test)
    endforeach()

    add_executable(workspaceview_test workspaceview_test.cpp)
    target_link_libraries(workspaceview_test PRIVATE mls_unit_test_main)
    target_include_directories(workspaceview_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(workspaceview_test PRIVATE cellbuffer matterm::transport matterm::vt matterm::terminal)
    add_test(NAME workspace_view COMMAND workspaceview_test)

    add_executable(textselection_test textselection_test.cpp)
    target_link_libraries(textselection_test PRIVATE mls_unit_test_main)
    target_include_directories(textselection_test PRIVATE ../src/frontend)
    target_link_libraries(textselection_test PRIVATE matterm::terminal)
    add_test(NAME text_selection COMMAND textselection_test)

    add_executable(framesignature_test framesignature_test.cpp)
    target_link_libraries(framesignature_test PRIVATE mls_unit_test_main)
    target_include_directories(framesignature_test PRIVATE ../src/frontend)
    target_link_libraries(framesignature_test PRIVATE cellbuffer)
    add_test(NAME frame_signature COMMAND framesignature_test)

    add_executable(wrapmark_test wrapmark_test.cpp)
    target_link_libraries(wrapmark_test PRIVATE mls_unit_test_main)
    target_include_directories(wrapmark_test PRIVATE ../src/render ../src/core)
    add_test(NAME wrap_mark COMMAND wrapmark_test)

    add_executable(sessionsnapshot_test sessionsnapshot_test.cpp)
    target_link_libraries(sessionsnapshot_test PRIVATE mls_unit_test_main)
    target_include_directories(sessionsnapshot_test PRIVATE ../src/frontend)
    target_link_libraries(sessionsnapshot_test PRIVATE palette)
    add_test(NAME session_snapshot COMMAND sessionsnapshot_test)

    if(TARGET sessionfiles)
        add_executable(sessionfiles_test sessionfiles_test.cpp)
        target_link_libraries(sessionfiles_test PRIVATE mls_unit_test_main)
        target_link_libraries(sessionfiles_test PRIVATE sessionfiles)
        add_test(NAME session_files COMMAND sessionfiles_test)
    endif()

    add_executable(sessionrestore_test sessionrestore_test.cpp)
    target_link_libraries(sessionrestore_test PRIVATE mls_unit_test_main)
    target_include_directories(sessionrestore_test PRIVATE ../src/frontend)
    target_link_libraries(sessionrestore_test PRIVATE palette matterm::terminal)
    add_test(NAME session_restore COMMAND sessionrestore_test)

    add_executable(tabstrip_test tabstrip_test.cpp)
    target_link_libraries(tabstrip_test PRIVATE mls_unit_test_main)
    target_include_directories(tabstrip_test PRIVATE ../src/frontend)
    target_link_libraries(tabstrip_test PRIVATE palette)
    add_test(NAME tab_strip COMMAND tabstrip_test)

    add_executable(windowhit_test windowhit_test.cpp)
    target_link_libraries(windowhit_test PRIVATE mls_unit_test_main)
    target_include_directories(windowhit_test PRIVATE ../src/frontend)
    target_link_libraries(windowhit_test PRIVATE palette)
    add_test(NAME window_hit COMMAND windowhit_test)

    add_executable(ttyinput_test ttyinput_test.cpp)
    target_link_libraries(ttyinput_test PRIVATE mls_unit_test_main)
    target_include_directories(ttyinput_test PRIVATE ../src/frontend)
    target_link_libraries(ttyinput_test PRIVATE matterm::vt)
    add_test(NAME tty_input COMMAND ttyinput_test)

    add_executable(ttylist_test ttylist_test.cpp ../src/daemon/control.cpp)
    target_link_libraries(ttylist_test PRIVATE mls_unit_test_main)
    target_include_directories(ttylist_test PRIVATE ../src/frontend ../src/daemon)
    target_link_libraries(ttylist_test PRIVATE matterm::transport matterm::vt matterm::tty)
    add_test(NAME tty_list COMMAND ttylist_test)

    add_executable(ttyattach_test ttyattach_test.cpp ../src/daemon/control.cpp)
    target_link_libraries(ttyattach_test PRIVATE mls_unit_test_main)
    target_include_directories(ttyattach_test PRIVATE ../src/frontend ../src/daemon)
    target_link_libraries(ttyattach_test PRIVATE matterm::transport matterm::vt matterm::terminal matterm::ttymatterm)
    add_test(NAME tty_attach COMMAND ttyattach_test)

    add_executable(passthrough_test passthrough_test.cpp ../src/daemon/control.cpp)
    target_link_libraries(passthrough_test PRIVATE mls_unit_test_main)
    target_include_directories(passthrough_test PRIVATE ../src/frontend ../src/daemon)
    target_link_libraries(passthrough_test PRIVATE matterm::transport matterm::vt matterm::terminal matterm::ttymatterm)
    add_test(NAME passthrough COMMAND passthrough_test)

    add_executable(recoverylayouts_test recoverylayouts_test.cpp)
    target_link_libraries(recoverylayouts_test PRIVATE mls_unit_test_main sessionfiles)
    target_include_directories(recoverylayouts_test PRIVATE ../src/frontend ../src/platform/posix)
    add_test(NAME recovery_layouts COMMAND recoverylayouts_test)

    add_executable(serverwindow_test serverwindow_test.cpp)
    target_link_libraries(serverwindow_test PRIVATE mls_unit_test_main)
    target_include_directories(serverwindow_test PRIVATE ../src/frontend)
    add_test(NAME server_window COMMAND serverwindow_test)

    add_executable(emptyshell_test emptyshell_test.cpp)
    target_link_libraries(emptyshell_test PRIVATE mls_unit_test_main)
    target_include_directories(emptyshell_test PRIVATE ../src/frontend)
    add_test(NAME empty_shell COMMAND emptyshell_test)

    add_executable(perfclient_test perfclient_test.cpp)
    target_link_libraries(perfclient_test PRIVATE mls_unit_test_main)
    target_include_directories(perfclient_test PRIVATE ../src/frontend)
    add_test(NAME perf_client COMMAND perfclient_test)

    add_executable(restorecwd_test restorecwd_test.cpp)
    target_link_libraries(restorecwd_test PRIVATE mls_unit_test_main)
    target_include_directories(restorecwd_test PRIVATE ../src/frontend)
    add_test(NAME restore_cwd COMMAND restorecwd_test)

    add_executable(layoutsnapshot_test layoutsnapshot_test.cpp)
    target_link_libraries(layoutsnapshot_test PRIVATE mls_unit_test_main)
    target_include_directories(layoutsnapshot_test PRIVATE ../src/frontend)
    add_test(NAME layout_snapshot COMMAND layoutsnapshot_test)

    find_program(MATTERM_NODE node)
    if(MATTERM_NODE)
        # The browser's remembered session ids (web/sessionids.js), pure JS.
        add_test(NAME web_sessionids
            COMMAND ${MATTERM_NODE} ${PROJECT_SOURCE_DIR}/web/tools/test-sessionids.js)
    endif()

    add_executable(cursorglide_test cursorglide_test.cpp)
    target_link_libraries(cursorglide_test PRIVATE mls_unit_test_main)
    target_link_libraries(cursorglide_test PRIVATE cellbuffer)
    add_test(NAME cursor_glide COMMAND cursorglide_test)

    add_executable(palette_test palette_test.cpp)
    target_link_libraries(palette_test PRIVATE mls_unit_test_main)
    target_link_libraries(palette_test PRIVATE matterm::vt)
    add_test(NAME palette COMMAND palette_test)

    add_executable(inputencoder_test inputencoder_test.cpp)
    target_link_libraries(inputencoder_test PRIVATE mls_unit_test_main)
    target_link_libraries(inputencoder_test PRIVATE matterm::vt)
    add_test(NAME input_encoder COMMAND inputencoder_test)

    add_executable(mouseroute_test mouseroute_test.cpp)
    target_link_libraries(mouseroute_test PRIVATE mls_unit_test_main)
    target_include_directories(mouseroute_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(mouseroute_test PRIVATE cellbuffer matterm::vt)
    add_test(NAME mouse_route COMMAND mouseroute_test)

    add_executable(protocol_test protocol_test.cpp)
    target_link_libraries(protocol_test PRIVATE mls_unit_test_main)
    target_link_libraries(protocol_test PRIVATE matterm::protocol)
    add_test(NAME protocol COMMAND protocol_test)

    add_executable(protocolfuzz_test protocolfuzz_test.cpp)
    target_link_libraries(protocolfuzz_test PRIVATE mls_unit_test_main)
    target_link_libraries(protocolfuzz_test PRIVATE matterm::transport)
    add_test(NAME protocol_fuzz COMMAND protocolfuzz_test)
    add_executable(vtfuzz_test vtfuzz_test.cpp)
    target_link_libraries(vtfuzz_test PRIVATE mls_unit_test_main)
    target_link_libraries(vtfuzz_test PRIVATE matterm::vt)
    add_test(NAME vt_fuzz COMMAND vtfuzz_test)
    set_tests_properties(protocol_fuzz vt_fuzz PROPERTIES TIMEOUT 10)
    if(TARGET matterm-server-core)
        add_executable(serverfuzz_test serverfuzz_test.cpp)
        target_link_libraries(serverfuzz_test PRIVATE mls_unit_test_main)
        target_link_libraries(serverfuzz_test PRIVATE matterm-server-core)
        add_test(NAME server_fuzz COMMAND serverfuzz_test)
        set_tests_properties(server_fuzz PROPERTIES TIMEOUT 10)
    endif()

    add_executable(serversession_test serversession_test.cpp)
    target_link_libraries(serversession_test PRIVATE mls_unit_test_main)
    target_link_libraries(serversession_test PRIVATE matterm::protocol)
    add_test(NAME server_session COMMAND serversession_test)

    add_executable(clientsession_test clientsession_test.cpp)
    target_link_libraries(clientsession_test PRIVATE mls_unit_test_main)
    target_link_libraries(clientsession_test PRIVATE matterm::transport)
    add_test(NAME client_session COMMAND clientsession_test)

    if(UNIX)
        add_executable(unixchannel_test unixchannel_test.cpp)
        target_link_libraries(unixchannel_test PRIVATE mls_unit_test_main)
        target_link_libraries(unixchannel_test PRIVATE matterm::unixchannel matterm::transport)
        add_test(NAME unix_channel COMMAND unixchannel_test)
    endif()

    add_executable(ui_test ui_test.cpp)
    target_link_libraries(ui_test PRIVATE mls_unit_test_main)
    target_include_directories(ui_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(ui_test PRIVATE cellbuffer)
    add_test(NAME ui COMMAND ui_test)

    add_executable(copymode_test copymode_test.cpp)
    target_link_libraries(copymode_test PRIVATE mls_unit_test_main)
    target_include_directories(copymode_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(copymode_test PRIVATE matterm::terminal)
    add_test(NAME copy_mode COMMAND copymode_test)

    add_executable(daemoncommands_test daemoncommands_test.cpp)
    target_link_libraries(daemoncommands_test PRIVATE mls_unit_test_main)
    target_include_directories(daemoncommands_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(daemoncommands_test PRIVATE cellbuffer)
    add_test(NAME daemon_commands COMMAND daemoncommands_test)

    add_executable(restoreprograms_test restoreprograms_test.cpp)
    target_link_libraries(restoreprograms_test PRIVATE mls_unit_test_main)
    target_include_directories(restoreprograms_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(restoreprograms_test PRIVATE cellbuffer)
    add_test(NAME restore_programs COMMAND restoreprograms_test)

    add_executable(clioptions_test clioptions_test.cpp)
    target_link_libraries(clioptions_test PRIVATE mls_unit_test_main)
    target_include_directories(clioptions_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_compile_definitions(clioptions_test PRIVATE MATTERM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    add_test(NAME cli_options COMMAND clioptions_test)

    add_executable(commandregistry_test commandregistry_test.cpp)
    target_link_libraries(commandregistry_test PRIVATE mls_unit_test_main)
    target_include_directories(commandregistry_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME command_registry COMMAND commandregistry_test)

    add_executable(terminalview_test terminalview_test.cpp)
    target_link_libraries(terminalview_test PRIVATE mls_unit_test_main)
    target_include_directories(terminalview_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(terminalview_test PRIVATE matterm::transport matterm::vt matterm::terminal)
    add_test(NAME terminal_view COMMAND terminalview_test)
    add_executable(notice_test notice_test.cpp)
    target_link_libraries(notice_test PRIVATE mls_unit_test_main)
    target_include_directories(notice_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    target_link_libraries(notice_test PRIVATE matterm::transport matterm::vt matterm::terminal)
    add_test(NAME notice COMMAND notice_test)

    if(UNIX)
        add_executable(daemonlink_test daemonlink_test.cpp)
        target_link_libraries(daemonlink_test PRIVATE mls_unit_test_main)
        target_include_directories(daemonlink_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_link_libraries(daemonlink_test PRIVATE matterm::transport matterm::unixchannel matterm::vt matterm::terminal)
        add_test(NAME daemon_link COMMAND daemonlink_test)
    endif()

    add_executable(socketpath_test socketpath_test.cpp ../src/daemon/socketpath.cpp)
    target_link_libraries(socketpath_test PRIVATE mls_unit_test_main)
    target_include_directories(socketpath_test PRIVATE ../src/daemon)
    add_test(NAME socket_path COMMAND socketpath_test)

    add_executable(scriptedlink_test scriptedlink_test.cpp)
    target_link_libraries(scriptedlink_test PRIVATE mls_unit_test_main)
    target_link_libraries(scriptedlink_test PRIVATE matterm::transport matterm::vt)
    add_test(NAME scripted_link COMMAND scriptedlink_test)

    add_executable(windowsnap_test windowsnap_test.cpp)
    target_link_libraries(windowsnap_test PRIVATE mls_unit_test_main)
    target_include_directories(windowsnap_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME window_snap COMMAND windowsnap_test)

    file(GLOB FAKEOS_TESTS CONFIGURE_DEPENDS fakeos_*_test.cpp)
    add_executable(fakeos_test ${FAKEOS_TESTS})
    target_link_libraries(fakeos_test PRIVATE mls_unit_test_main)
    target_link_libraries(fakeos_test PRIVATE matterm::fakeos matterm::vt matterm::transport)
    # The about command's numbers are re-counted from the sources by its test.
    target_compile_definitions(fakeos_test PRIVATE MATTERM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    add_test(NAME fakeos COMMAND fakeos_test)
    add_test(NAME fakeos_includes
        COMMAND ${CMAKE_COMMAND} -DFAKEOS_DIR=${PROJECT_SOURCE_DIR}/src/fakeos
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_fakeos_includes.cmake)

    file(GLOB TTY_TESTS CONFIGURE_DEPENDS tty_*_test.cpp)
    add_executable(tty_test ${TTY_TESTS})
    target_link_libraries(tty_test PRIVATE mls_unit_test_main)
    target_link_libraries(tty_test PRIVATE matterm::tty matterm::vt)
    add_test(NAME tty COMMAND tty_test)
    if(UNIX)
        add_executable(ttyposix_test ttyposix_test.cpp)
        target_link_libraries(ttyposix_test PRIVATE mls_unit_test_main)
        target_link_libraries(ttyposix_test PRIVATE matterm::ttyposix)
        add_test(NAME tty_posix COMMAND ttyposix_test)
        if(TARGET ptylink)
            add_executable(tty_probe tty_probe.cpp)
            target_link_libraries(tty_probe PRIVATE matterm::ttyposix)
            add_executable(ttysession_test ttysession_test.cpp)
            target_link_libraries(ttysession_test PRIVATE mls_unit_test_main)
            target_link_libraries(ttysession_test PRIVATE matterm::ptylink)
            target_compile_definitions(ttysession_test PRIVATE TTY_PROBE="$<TARGET_FILE:tty_probe>")
            add_dependencies(ttysession_test tty_probe)
            add_test(NAME tty_session COMMAND ttysession_test)
            set_tests_properties(tty_session PROPERTIES TIMEOUT 60)
        endif()
    endif()
    add_test(NAME tty_includes
        COMMAND ${CMAKE_COMMAND} -DFAKEOS_DIR=${PROJECT_SOURCE_DIR}/src/tty
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_fakeos_includes.cmake)

    add_executable(ttymatterm_test ttymatterm_test.cpp)
    target_link_libraries(ttymatterm_test PRIVATE mls_unit_test_main)
    target_link_libraries(ttymatterm_test PRIVATE matterm::ttymatterm matterm::vt)
    add_test(NAME tty_matterm COMMAND ttymatterm_test)

    add_executable(jsonvalue_test jsonvalue_test.cpp)
    target_link_libraries(jsonvalue_test PRIVATE mls_unit_test_main)
    target_include_directories(jsonvalue_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME json_value COMMAND jsonvalue_test)

    add_executable(perflog_test perflog_test.cpp)
    target_link_libraries(perflog_test PRIVATE mls_unit_test_main)
    target_include_directories(perflog_test PRIVATE ${PROJECT_SOURCE_DIR}/src)
    add_test(NAME perflog COMMAND perflog_test)

    add_executable(settingsui_test settingsui_test.cpp)
    target_link_libraries(settingsui_test PRIVATE mls_unit_test_main matterm::tty palette)
    target_include_directories(settingsui_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME settings_ui COMMAND settingsui_test)

    add_executable(settings_test settings_test.cpp)
    target_link_libraries(settings_test PRIVATE mls_unit_test_main)
    target_include_directories(settings_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME settings COMMAND settings_test)

    add_executable(settingswatch_test settingswatch_test.cpp)
    target_link_libraries(settingswatch_test PRIVATE mls_unit_test_main)
    target_include_directories(settingswatch_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME settings_watch COMMAND settingswatch_test)

    add_executable(themes_test themes_test.cpp)
    target_link_libraries(themes_test PRIVATE mls_unit_test_main palette)
    target_include_directories(themes_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME themes COMMAND themes_test)

    add_executable(jsonreaders_test jsonreaders_test.cpp)
    target_link_libraries(jsonreaders_test PRIVATE mls_unit_test_main palette)
    target_include_directories(jsonreaders_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend ${PROJECT_SOURCE_DIR}/lib/fast-json/include)
    target_compile_features(jsonreaders_test PRIVATE cxx_std_20) # fast-json needs C++20 (the client code is C++17)
    add_test(NAME json_readers COMMAND jsonreaders_test)

    add_executable(splitdecoration_test splitdecoration_test.cpp)
    target_link_libraries(splitdecoration_test PRIVATE mls_unit_test_main palette)
    target_include_directories(splitdecoration_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME split_decoration COMMAND splitdecoration_test)

    add_executable(attachreplacement_test attachreplacement_test.cpp)
    target_link_libraries(attachreplacement_test PRIVATE mls_unit_test_main)
    target_include_directories(attachreplacement_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME attach_replacement COMMAND attachreplacement_test)

    add_executable(ttysnapshot_test ttysnapshot_test.cpp)
    target_link_libraries(ttysnapshot_test PRIVATE mls_unit_test_main)
    target_link_libraries(ttysnapshot_test PRIVATE matterm::ttymatterm matterm::vt)
    add_test(NAME tty_snapshot COMMAND ttysnapshot_test)
    # Daemon checkpoints: full replay vs checkpoint + rest (docs/tasks/daemon-checkpoints.md).
    add_executable(checkpoint_equivalence_test checkpoint_equivalence_test.cpp)
    target_link_libraries(checkpoint_equivalence_test PRIVATE mls_unit_test_main)
    target_link_libraries(checkpoint_equivalence_test PRIVATE matterm::ttymatterm matterm::vt)
    add_test(NAME checkpoint_equivalence COMMAND checkpoint_equivalence_test)

    file(GLOB CHAT_TESTS CONFIGURE_DEPENDS chat_*_test.cpp)
    add_executable(chat_test ${CHAT_TESTS})
    target_link_libraries(chat_test PRIVATE mls_unit_test_main)
    target_link_libraries(chat_test PRIVATE matterm::chat matterm::vt palette)
    target_include_directories(chat_test PRIVATE ../src/frontend)
    add_test(NAME chat COMMAND chat_test)
    add_test(NAME chat_includes
        COMMAND ${CMAKE_COMMAND} -DFAKEOS_DIR=${PROJECT_SOURCE_DIR}/src/chat
                -P ${CMAKE_CURRENT_SOURCE_DIR}/check_fakeos_includes.cmake)

    add_executable(pipsynth_test pipsynth_test.cpp)
    target_link_libraries(pipsynth_test PRIVATE mls_unit_test_main)
    target_include_directories(pipsynth_test PRIVATE ${PROJECT_SOURCE_DIR}/app/demo)
    add_test(NAME pip_synth COMMAND pipsynth_test)

    add_executable(touchgesture_test touchgesture_test.cpp)
    target_link_libraries(touchgesture_test PRIVATE mls_unit_test_main)
    target_include_directories(touchgesture_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME touch_gesture COMMAND touchgesture_test)

    add_executable(keybar_test keybar_test.cpp)
    target_link_libraries(keybar_test PRIVATE mls_unit_test_main matterm::vt)
    target_include_directories(keybar_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME keybar COMMAND keybar_test)

    add_executable(sshconfighosts_test sshconfighosts_test.cpp)
    target_link_libraries(sshconfighosts_test PRIVATE mls_unit_test_main)
    target_include_directories(sshconfighosts_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME ssh_config_hosts COMMAND sshconfighosts_test)

    add_executable(fling_test fling_test.cpp)
    target_link_libraries(fling_test PRIVATE mls_unit_test_main)
    target_include_directories(fling_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME fling COMMAND fling_test)
    add_executable(scrollrecord_test scrollrecord_test.cpp)
    target_link_libraries(scrollrecord_test PRIVATE mls_unit_test_main)
    target_include_directories(scrollrecord_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME scroll_record COMMAND scrollrecord_test)
    add_executable(terminaljson_test terminaljson_test.cpp)
    target_link_libraries(terminaljson_test PRIVATE mls_unit_test_main)
    target_include_directories(terminaljson_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME terminal_json COMMAND terminaljson_test)
    add_executable(punycode_test punycode_test.cpp)
    target_link_libraries(punycode_test PRIVATE mls_unit_test_main)
    target_include_directories(punycode_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME punycode COMMAND punycode_test)

    add_executable(mobile_test mobile_test.cpp)
    target_link_libraries(mobile_test PRIVATE mls_unit_test_main matterm::transport)
    target_include_directories(mobile_test PRIVATE ${PROJECT_SOURCE_DIR}/src/mobile ${PROJECT_SOURCE_DIR}/src/frontend)
    add_test(NAME mobile COMMAND mobile_test)

    # The phone app's ssh link against an sshd of its own (test/mobile_ssh_e2e.cpp).
    find_program(MATTERM_SSHD sshd PATHS /usr/sbin NO_DEFAULT_PATH)
    find_program(MATTERM_SSH_KEYGEN ssh-keygen)
    if(TARGET matterm-mobile-core AND TARGET matmux AND TARGET matterm-daemon AND MATTERM_SSHD AND MATTERM_SSH_KEYGEN)
        add_executable(mobile_ssh_e2e mobile_ssh_e2e.cpp)
        target_link_libraries(mobile_ssh_e2e PRIVATE matterm-mobile-core ssh)
        add_test(NAME mobile_ssh_e2e
            COMMAND mobile_ssh_e2e ${CMAKE_CURRENT_BINARY_DIR}/mobile_ssh_e2e.work $<TARGET_FILE:matmux>
                    $<TARGET_FILE:matterm-daemon>)
        set_tests_properties(mobile_ssh_e2e PROPERTIES TIMEOUT 240)
    endif()

    add_executable(scrollviewport_test
        scrollviewport_test.cpp
    )
    target_link_libraries(scrollviewport_test PRIVATE mls_unit_test_main)
    target_link_libraries(scrollviewport_test PRIVATE terminalmemory)
    add_test(NAME scroll_viewport COMMAND scrollviewport_test)

    add_executable(democontent_test
        democontent_test.cpp
    )
    target_link_libraries(democontent_test PRIVATE mls_unit_test_main)
    target_link_libraries(democontent_test PRIVATE democontent)
    add_test(NAME demo_content COMMAND democontent_test)

    if(TARGET glyphatlas)
    add_executable(glyphatlas_test
        glyphatlas_test.cpp
    )
    target_link_libraries(glyphatlas_test PRIVATE mls_unit_test_main)
    target_link_libraries(glyphatlas_test PRIVATE glyphatlas)

    add_executable(sdlbackend_test
        sdlbackend_test.cpp
    )
    target_link_libraries(sdlbackend_test PRIVATE mls_unit_test_main)
    target_link_libraries(sdlbackend_test PRIVATE cellbuffer terminalmemory sdlbackend matterm::terminal)
    endif()

    if(TARGET ptyprocess)
        add_executable(pty_test_child pty_test_child.cpp)
        target_compile_features(pty_test_child PRIVATE cxx_std_17)
        add_executable(ptyprocess_test ptyprocess_test.cpp)
        target_link_libraries(ptyprocess_test PRIVATE mls_unit_test_main)
        target_link_libraries(ptyprocess_test PRIVATE matterm::pty)
        target_compile_definitions(ptyprocess_test PRIVATE PTY_TEST_CHILD="$<TARGET_FILE:pty_test_child>")
        add_dependencies(ptyprocess_test pty_test_child)
        add_test(NAME pty_process COMMAND ptyprocess_test)
        set_tests_properties(pty_process PROPERTIES TIMEOUT 20)
        add_executable(tabs_stress_test tabs_stress_test.cpp)
        target_link_libraries(tabs_stress_test PRIVATE mls_unit_test_main)
        target_include_directories(tabs_stress_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_link_libraries(tabs_stress_test PRIVATE cellbuffer matterm::ptylink matterm::transport matterm::vt matterm::terminal)
        add_test(NAME tabs_stress COMMAND tabs_stress_test)
        set_tests_properties(tabs_stress PROPERTIES TIMEOUT 120)
        if(TARGET sessionfiles)
            add_executable(panestate_test panestate_test.cpp)
            target_link_libraries(panestate_test PRIVATE mls_unit_test_main)
            target_link_libraries(panestate_test PRIVATE matterm::ptylink sessionfiles)
            add_test(NAME pane_state COMMAND panestate_test)
            set_tests_properties(pane_state PROPERTIES TIMEOUT 60)
        endif()
        add_executable(ptylink_test ptylink_test.cpp)
        target_link_libraries(ptylink_test PRIVATE mls_unit_test_main)
        target_link_libraries(ptylink_test PRIVATE matterm::ptylink)
        target_compile_definitions(ptylink_test PRIVATE PTY_TEST_CHILD="$<TARGET_FILE:pty_test_child>")
        add_dependencies(ptylink_test pty_test_child)
        add_test(NAME pty_link COMMAND ptylink_test)
        set_tests_properties(pty_link PROPERTIES TIMEOUT 20)
        add_executable(ptysession_test ptysession_test.cpp)
        target_link_libraries(ptysession_test PRIVATE mls_unit_test_main)
        target_link_libraries(ptysession_test PRIVATE matterm::session)
        target_compile_definitions(ptysession_test PRIVATE PTY_TEST_CHILD="$<TARGET_FILE:pty_test_child>")
        add_dependencies(ptysession_test pty_test_child)
        find_program(MATTERM_TEST_BASH bash)
        if(MATTERM_TEST_BASH)
            target_compile_definitions(ptysession_test PRIVATE MATTERM_TEST_BASH="${MATTERM_TEST_BASH}")
        endif()
        find_program(MATTERM_TEST_TOP top)
        if(MATTERM_TEST_TOP)
            target_compile_definitions(ptysession_test PRIVATE MATTERM_TEST_TOP="${MATTERM_TEST_TOP}")
        endif()
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import curses"
                RESULT_VARIABLE MATTERM_CURSES_RESULT OUTPUT_QUIET ERROR_QUIET)
            if(MATTERM_CURSES_RESULT EQUAL 0)
                target_compile_definitions(ptysession_test PRIVATE
                    MATTERM_TEST_PYTHON="${Python3_EXECUTABLE}"
                    MATTERM_TEST_CURSES_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/curses_test_child.py")
            endif()
        endif()
        add_test(NAME pty_session COMMAND ptysession_test)
        set_tests_properties(pty_session PROPERTIES TIMEOUT 20)
    endif()

    if(TARGET matterm-terminal-bench)
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND)
            add_test(NAME terminal_bench_dsr_smoke
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/terminalbench_smoke.py"
                    $<TARGET_FILE:matterm-terminal-bench>)
            set_tests_properties(terminal_bench_dsr_smoke PROPERTIES TIMEOUT 15)
        endif()
    endif()
    if(TARGET matterm-parser-bench)
        foreach(workload IN ITEMS long short color redraw)
            add_test(NAME parser_bench_${workload}_smoke
                COMMAND matterm-parser-bench ${workload} 8192 17 1)
        endforeach()
    endif()

    if(TARGET matterm-server-core)
        foreach(name IN ITEMS serverauth serverratelimiter serverintegration serverlifecycle serverconfig serversecurity serverproxysecurity serverreplay serverregistry serversessions sessionsreview tabsreview)
            if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${name}_test.cpp")
                add_executable(${name}_test ${name}_test.cpp)
                target_link_libraries(${name}_test PRIVATE mls_unit_test_main)
                target_link_libraries(${name}_test PRIVATE matterm-server-core)
                add_test(NAME ${name} COMMAND ${name}_test)
                set_tests_properties(${name} PROPERTIES TIMEOUT 60)
                target_compile_definitions(${name}_test PRIVATE MATTERM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
            endif()
        endforeach()
    endif()

    if(TARGET matterm-daemon-core)
        add_executable(daemon_test daemon_test.cpp)
        target_link_libraries(daemon_test PRIVATE mls_unit_test_main)
        target_link_libraries(daemon_test PRIVATE matterm-daemon-core)
        add_test(NAME daemon COMMAND daemon_test)

        # matterm --attach-tty against a real daemon, in real ptys (needs python3). Run with
        # matterm and with a program that links only the SDL-free library.
        find_package(Python3 COMPONENTS Interpreter QUIET)
        if(Python3_Interpreter_FOUND AND TARGET matterm AND TARGET matterm-daemon-e2e AND TARGET attachtty)
            add_executable(attachtty_probe attachtty_main.cpp)
            target_link_libraries(attachtty_probe PRIVATE matterm::attachtty)
            add_test(NAME attach_tty_pty
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/attachtty_pty.py"
                        $<TARGET_FILE:matterm> $<TARGET_FILE:matterm-daemon-e2e>)
            set_tests_properties(attach_tty_pty PROPERTIES TIMEOUT 120)
            add_test(NAME attach_tty_pty_nosdl
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/attachtty_pty.py"
                        $<TARGET_FILE:attachtty_probe> $<TARGET_FILE:matterm-daemon-e2e>)
            set_tests_properties(attach_tty_pty_nosdl PROPERTIES TIMEOUT 120)
        endif()

        # matmux in passthrough mode (the host terminal keeps its scrollback), real daemon, real ptys.
        if(Python3_Interpreter_FOUND AND TARGET matmux AND TARGET matterm-daemon-e2e)
            add_test(NAME matmux_pty
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/matmux_pty.py"
                        $<TARGET_FILE:matmux> $<TARGET_FILE:matterm-daemon-e2e>)
            set_tests_properties(matmux_pty PROPERTIES TIMEOUT 180)
        endif()

        if(Python3_Interpreter_FOUND AND TARGET matterm AND TARGET matterm-daemon)
            add_test(NAME native_perf_log
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/native_perf_log.py"
                        $<TARGET_FILE:matterm> $<TARGET_FILE:matterm-daemon>)
            set_tests_properties(native_perf_log PROPERTIES TIMEOUT 100)
            add_test(NAME settings_native
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/settings_native.py"
                    "$<TARGET_FILE:matterm>" "$<TARGET_FILE:matterm-daemon>")
            set_tests_properties(settings_native PROPERTIES TIMEOUT 100)

            add_test(NAME recovery_native
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/recovery_native.py"
                    $<TARGET_FILE:matterm> $<TARGET_FILE:matterm-daemon>)
            set_tests_properties(recovery_native PROPERTIES TIMEOUT 60)

            add_test(NAME window_detach_native
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/window_detach_native.py"
                    $<TARGET_FILE:matterm> $<TARGET_FILE:matterm-daemon>)
            set_tests_properties(window_detach_native PROPERTIES TIMEOUT 100)

            add_test(NAME attach_here_native
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/attach_here_native.py"
                    $<TARGET_FILE:matterm> $<TARGET_FILE:matterm-daemon>)
            set_tests_properties(attach_here_native PROPERTIES TIMEOUT 180)
        endif()

        # Native startup failure reaches the GUI status protocol without a display or real SSH.
        if(Python3_Interpreter_FOUND AND TARGET matterm)
            add_test(NAME server_status_native
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/server_status_native.py"
                        $<TARGET_FILE:matterm>)
            set_tests_properties(server_status_native PROPERTIES TIMEOUT 30)
            if(TARGET matterm-daemon)
                add_test(NAME server_install_prompt_native
                    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/server_install_prompt_native.py"
                            $<TARGET_FILE:matterm> "${CMAKE_CURRENT_SOURCE_DIR}/fakessh.py")
                set_tests_properties(server_install_prompt_native PROPERTIES TIMEOUT 50)
            endif()
        endif()

        # Detach tab, then Attach tab... is offered: local daemon, and --daemon-host through the fake ssh.
        if(Python3_Interpreter_FOUND AND TARGET matterm)
            foreach(mode local remote)
                add_test(NAME layout_smoke_${mode}
                    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/layout_smoke.py"
                            $<TARGET_FILE:matterm> $<TARGET_FILE:matterm-daemon>
                            "${CMAKE_CURRENT_SOURCE_DIR}/fakessh.py" ${mode})
                set_tests_properties(layout_smoke_${mode} PROPERTIES TIMEOUT 200)
            endforeach()
        endif()

        add_executable(daemonversion_test daemonversion_test.cpp)
        target_link_libraries(daemonversion_test PRIVATE mls_unit_test_main)
        target_include_directories(daemonversion_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_link_libraries(daemonversion_test PRIVATE matterm-daemon-core matterm::unixchannel matterm::transport matterm::vt matterm::terminal)
        target_compile_definitions(daemonversion_test PRIVATE MATTERM_DAEMON_BIN="$<TARGET_FILE:matterm-daemon>"
                                   MATTERM_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
        add_dependencies(daemonversion_test matterm-daemon)
        add_test(NAME daemon_version COMMAND daemonversion_test)
        if(TARGET matmux AND TARGET matterm AND Python3_Interpreter_FOUND)
            add_test(NAME settings_pty
                COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/settings_pty.py"
                    "$<TARGET_FILE:matterm>" "$<TARGET_FILE:matmux>")
            set_tests_properties(settings_pty PROPERTIES TIMEOUT 60)
        endif()
        if(TARGET matmux AND Python3_Interpreter_FOUND)
            add_test(NAME matmux COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/matmux_test.py
                     $<TARGET_FILE:matmux> $<TARGET_FILE:matterm-daemon>)
            set_tests_properties(matmux PROPERTIES TIMEOUT 90)
        endif()
        add_executable(daemoninstall_test daemoninstall_test.cpp)
        target_link_libraries(daemoninstall_test PRIVATE mls_unit_test_main)
        target_include_directories(daemoninstall_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend ${PROJECT_SOURCE_DIR}/src/daemon)
        add_test(NAME daemon_install COMMAND daemoninstall_test)
        add_executable(daemoncreate_test daemoncreate_test.cpp)
        target_link_libraries(daemoncreate_test PRIVATE mls_unit_test_main)
        target_include_directories(daemoncreate_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_link_libraries(daemoncreate_test PRIVATE matterm-daemon-core matterm::unixchannel matterm::transport)
        add_test(NAME daemon_create COMMAND daemoncreate_test)
        # Rich-list backend metadata (agent2-owned registration block).
        add_executable(sessiondetails_test sessiondetails_test.cpp)
        target_link_libraries(sessiondetails_test PRIVATE mls_unit_test_main matterm-daemon-wire)
        add_test(NAME session_details COMMAND sessiondetails_test)
        add_executable(previewcache_test previewcache_test.cpp)
        target_link_libraries(previewcache_test PRIVATE mls_unit_test_main matterm-daemon-core)
        add_test(NAME preview_cache COMMAND previewcache_test)
        add_executable(daemonmetadata_test daemonmetadata_test.cpp)
        target_link_libraries(daemonmetadata_test PRIVATE mls_unit_test_main matterm-daemon-core matterm::unixchannel matterm::transport)
        target_include_directories(daemonmetadata_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        add_test(NAME daemon_metadata COMMAND daemonmetadata_test)
        set_tests_properties(daemon_metadata PROPERTIES TIMEOUT 60)
        add_executable(daemonperf_test daemonperf_test.cpp)
        target_link_libraries(daemonperf_test PRIVATE mls_unit_test_main matterm-daemon-core matterm::unixchannel matterm::transport)
        target_include_directories(daemonperf_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        add_test(NAME daemon_perf COMMAND daemonperf_test)
        add_executable(daemonhandover_test daemonhandover_test.cpp)
        target_link_libraries(daemonhandover_test PRIVATE mls_unit_test_main matterm-daemon-core)
        add_test(NAME daemon_handover COMMAND daemonhandover_test)
        add_executable(daemonend_test daemonend_test.cpp)
        target_link_libraries(daemonend_test PRIVATE mls_unit_test_main)
        target_include_directories(daemonend_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_link_libraries(daemonend_test PRIVATE matterm-daemon-core matterm::unixchannel matterm::transport)
        add_test(NAME daemon_end COMMAND daemonend_test)
        add_executable(daemonfiles_test daemonfiles_test.cpp)
        target_link_libraries(daemonfiles_test PRIVATE mls_unit_test_main matterm-daemon-core matterm::unixchannel matterm::transport)
        add_test(NAME daemon_files COMMAND daemonfiles_test)
        add_executable(daemontidy_test daemontidy_test.cpp)
        target_link_libraries(daemontidy_test PRIVATE mls_unit_test_main matterm-daemon-core)
        add_test(NAME daemon_tidy COMMAND daemontidy_test)
        add_executable(filesession_test filesession_test.cpp)
        target_include_directories(filesession_test PRIVATE ${PROJECT_SOURCE_DIR}/src/mobile)
        target_link_libraries(filesession_test PRIVATE mls_unit_test_main matterm-daemon-core matterm::unixchannel matterm::transport)
        add_test(NAME file_session COMMAND filesession_test)
        add_executable(daemonchoice_test daemonchoice_test.cpp)
        target_link_libraries(daemonchoice_test PRIVATE mls_unit_test_main)
        target_include_directories(daemonchoice_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_link_libraries(daemonchoice_test PRIVATE matterm-daemon-wire matterm::unixchannel matterm::transport)
        add_test(NAME daemon_choice COMMAND daemonchoice_test)
        add_executable(daemonadmin_test daemonadmin_test.cpp)
        target_link_libraries(daemonadmin_test PRIVATE mls_unit_test_main)
        target_include_directories(daemonadmin_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_link_libraries(daemonadmin_test PRIVATE matterm-daemon-core matterm::unixchannel matterm::transport matterm::vt matterm::terminal)
        add_test(NAME daemon_admin COMMAND daemonadmin_test)
        add_executable(daemonclient_test daemonclient_test.cpp)
        target_link_libraries(daemonclient_test PRIVATE mls_unit_test_main)
        target_include_directories(daemonclient_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_compile_definitions(daemonclient_test PRIVATE MATTERM_DAEMON_BIN="$<TARGET_FILE:matterm-daemon>")
        target_link_libraries(daemonclient_test PRIVATE matterm-daemon-core matterm::unixchannel matterm::transport matterm::vt matterm::terminal)
        add_dependencies(daemonclient_test matterm-daemon)
        add_test(NAME daemon_client COMMAND daemonclient_test)
        set_tests_properties(daemon PROPERTIES TIMEOUT 120)
        add_executable(sshtunnel_test sshtunnel_test.cpp)
        target_link_libraries(sshtunnel_test PRIVATE mls_unit_test_main)
        target_include_directories(sshtunnel_test PRIVATE ${PROJECT_SOURCE_DIR}/src/frontend)
        target_compile_definitions(sshtunnel_test PRIVATE MATTERM_DAEMON_BIN="$<TARGET_FILE:matterm-daemon>"
                                   FAKE_SSH="${CMAKE_CURRENT_SOURCE_DIR}/fakessh.py"
                                   FAKE_WAYPIPE="${CMAKE_CURRENT_SOURCE_DIR}/fakewaypipe.py")
        target_link_libraries(sshtunnel_test PRIVATE matterm-daemon-core matterm::unixchannel matterm::transport matterm::vt matterm::terminal)
        add_dependencies(sshtunnel_test matterm-daemon)
        if(TARGET matmux)
            add_dependencies(sshtunnel_test matmux)
        endif()
        add_test(NAME ssh_tunnel COMMAND sshtunnel_test)
        set_tests_properties(ssh_tunnel PROPERTIES TIMEOUT 120)
        add_executable(localsessions_test localsessions_test.cpp)
        target_link_libraries(localsessions_test PRIVATE mls_unit_test_main)
        target_link_libraries(localsessions_test PRIVATE matterm-daemon-core)
        add_test(NAME localsessions COMMAND localsessions_test)
        set_tests_properties(localsessions PROPERTIES TIMEOUT 120)
        add_executable(daemonreview_test daemonreview_test.cpp)
        target_link_libraries(daemonreview_test PRIVATE mls_unit_test_main)
        target_link_libraries(daemonreview_test PRIVATE matterm-daemon-core)
        target_compile_definitions(daemonreview_test PRIVATE MATTERM_E2E_HELPER="$<TARGET_FILE:matterm-daemon-e2e>")
        add_dependencies(daemonreview_test matterm-daemon-e2e)
        add_test(NAME daemonreview COMMAND daemonreview_test)
        set_tests_properties(daemonreview PROPERTIES TIMEOUT 180)
    endif()

    if(TARGET matterm)
        add_test(NAME terminal_cli_help
            COMMAND "${CMAKE_COMMAND}" "-DAPP=$<TARGET_FILE:matterm>"
                -P "${CMAKE_CURRENT_SOURCE_DIR}/terminal_cli.cmake")
        set_tests_properties(terminal_cli_help PROPERTIES TIMEOUT 10)
    endif()

    set(TEST_FONT_FILE "" CACHE FILEPATH "TrueType font for atlas and rendering tests")
    if(NOT TEST_FONT_FILE AND MATTERM_ASSET_JetBrainsMono-Regular.ttf)
        set(TEST_FONT_FILE "${MATTERM_ASSET_JetBrainsMono-Regular.ttf}")
    endif()
    if(TEST_FONT_FILE AND TARGET chat_test)
        set_tests_properties(chat PROPERTIES ENVIRONMENT "CHAT_TEST_FONT=${TEST_FONT_FILE}")
    endif()
    if(TEST_FONT_FILE AND TARGET glyphatlas)
        if(NOT EXISTS "${TEST_FONT_FILE}")
            message(FATAL_ERROR "TEST_FONT_FILE does not exist: ${TEST_FONT_FILE}")
        endif()
        add_test(NAME glyph_atlas COMMAND glyphatlas_test)
        set_tests_properties(glyph_atlas PROPERTIES
            ENVIRONMENT "GLYPH_TEST_FONT=${TEST_FONT_FILE}")
        add_test(NAME sdl_backend COMMAND sdlbackend_test)
        set_tests_properties(sdl_backend PROPERTIES
            ENVIRONMENT "GLYPH_TEST_FONT=${TEST_FONT_FILE};SDL_VIDEODRIVER=dummy")
        if(TARGET matterm-render-demo)
            add_test(NAME glyph_render_smoke
                COMMAND matterm-render-demo "${TEST_FONT_FILE}" --smoke-test)
            set_tests_properties(glyph_render_smoke PROPERTIES
                ENVIRONMENT "SDL_VIDEODRIVER=dummy")
        if(TARGET matterm-demo AND TARGET ptylink)
            add_executable(demotty_test demotty_test.cpp)
            target_link_libraries(demotty_test PRIVATE mls_unit_test_main)
            target_link_libraries(demotty_test PRIVATE matterm::ptylink)
            target_compile_definitions(demotty_test PRIVATE DEMO_BINARY="$<TARGET_FILE:matterm-demo>")
            add_dependencies(demotty_test matterm-demo)
            add_test(NAME demo_tty COMMAND demotty_test)
            set_tests_properties(demo_tty PROPERTIES TIMEOUT 60)
        endif()
        if(TARGET matterm-demo)
            add_test(NAME demo_render_smoke
                COMMAND matterm-demo "${TEST_FONT_FILE}" --smoke-test)
            set_tests_properties(demo_render_smoke PROPERTIES
                ENVIRONMENT "SDL_VIDEODRIVER=dummy")
            # The pips go through SDL audio (a dummy device here) while text is revealed.
            add_test(NAME demo_sound_smoke
                COMMAND matterm-demo "${TEST_FONT_FILE}" --sound --smoke-test)
            set_tests_properties(demo_sound_smoke PROPERTIES
                ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
        endif()
            add_test(NAME terminal_model_render_smoke
                COMMAND matterm-lib-demo "${TEST_FONT_FILE}" --smoke-test)
            set_tests_properties(terminal_model_render_smoke PROPERTIES
                ENVIRONMENT "SDL_VIDEODRIVER=dummy")
        endif()
        if(TARGET matterm)
            add_test(NAME vt_frontend_render_smoke
                COMMAND matterm "${TEST_FONT_FILE}" --smoke-test)
            set_tests_properties(vt_frontend_render_smoke PROPERTIES
                ENVIRONMENT "SDL_VIDEODRIVER=dummy")
            add_test(NAME vt_frontend_font_size_12
                COMMAND matterm "${TEST_FONT_FILE}" --font-size 12 --smoke-test)
            set_tests_properties(vt_frontend_font_size_12 PROPERTIES
                ENVIRONMENT "SDL_VIDEODRIVER=dummy")
            if(TARGET ptysession)
                add_test(NAME pty_frontend_render_smoke
                    COMMAND matterm "${TEST_FONT_FILE}" --font-size 12 --pty-smoke-test -- $<TARGET_FILE:pty_test_child> vt)
                set_tests_properties(pty_frontend_render_smoke PROPERTIES
                    ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 15)
                add_test(NAME pty_frontend_tabs_smoke
                    COMMAND matterm "${TEST_FONT_FILE}" --font-size 12 --pty-tabs-smoke-test -- /bin/sh -c
                        "while :; do echo tick; sleep 0.02; done")
                set_tests_properties(pty_frontend_tabs_smoke PROPERTIES
                    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/smoke-config" TIMEOUT 30)
                # The own frame (--borderless with the hit test assumed: the dummy driver has none): the border
                # and the inset layout under the same script as above.
                add_test(NAME pty_frontend_tabs_smoke_borderless
                    COMMAND matterm "${TEST_FONT_FILE}" --font-size 12 --borderless --pty-tabs-smoke-test -- /bin/sh -c
                        "while :; do echo tick; sleep 0.02; done")
                set_tests_properties(pty_frontend_tabs_smoke_borderless PROPERTIES
                    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;MATTERM_ASSUME_HIT_TEST=1;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/smoke-config-borderless" TIMEOUT 30)
                add_test(NAME pty_frontend_smooth_cursor_smoke
                    COMMAND matterm "${TEST_FONT_FILE}" --smooth-cursor -- /bin/sh -c
                        "printf 'cursor'; sleep 0.1; printf '\\r\\nmove'; sleep 0.1; test \"$1\" = --help" sh --help)
                set_tests_properties(pty_frontend_smooth_cursor_smoke PROPERTIES
                    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software" TIMEOUT 15)
                add_test(NAME pty_frontend_closes_on_exit
                    COMMAND matterm "${TEST_FONT_FILE}" -- /bin/sh -c "exit 0")
                set_tests_properties(pty_frontend_closes_on_exit PROPERTIES
                    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software" TIMEOUT 5)
                add_test(NAME pty_frontend_advertises_truecolor
                    COMMAND matterm "${TEST_FONT_FILE}" --term xterm-256color -- /bin/sh -c
                        "test \"$COLORTERM\" = truecolor && test \"$TERM\" = xterm-256color")
                set_tests_properties(pty_frontend_advertises_truecolor PROPERTIES
                    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software;COLORTERM=stale" TIMEOUT 5)
                add_test(NAME pty_frontend_reports_palette
                    COMMAND matterm "${TEST_FONT_FILE}" -- $<TARGET_FILE:pty_test_child> colors)
                set_tests_properties(pty_frontend_reports_palette PROPERTIES
                    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software" TIMEOUT 5)
                add_test(NAME pty_frontend_records_raw_output
                    COMMAND "${CMAKE_COMMAND}" "-DAPP=$<TARGET_FILE:matterm>" "-DFONT=${TEST_FONT_FILE}"
                        -P "${CMAKE_CURRENT_SOURCE_DIR}/pty_recording.cmake")
                set_tests_properties(pty_frontend_records_raw_output PROPERTIES
                    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_RENDER_DRIVER=software" TIMEOUT 15)
            endif()
        endif()
        if(MATTERM_BUNDLE_FONT)
            foreach(app IN ITEMS matterm matterm-render-demo matterm-lib-demo matterm-demo)
                if(TARGET ${app})
                    add_test(NAME ${app}_default_font COMMAND ${app} --smoke-test)
                    set_tests_properties(${app}_default_font PROPERTIES
                        ENVIRONMENT "SDL_VIDEODRIVER=dummy"
                        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}")
                endif()
            endforeach()
        endif()
    else()
        message(STATUS "Set TEST_FONT_FILE to enable font-dependent atlas and rendering tests")
    endif()
endif()

# mattrix needs no SDL: its terminal test runs wherever the PTY adapter does.
if(BUILD_TESTING AND TARGET mattrix AND TARGET ptylink)
    add_executable(mattrixtty_test mattrixtty_test.cpp)
    target_link_libraries(mattrixtty_test PRIVATE mls_unit_test_main)
    target_link_libraries(mattrixtty_test PRIVATE matterm::ptylink)
    target_compile_definitions(mattrixtty_test PRIVATE MATTRIX_BINARY="$<TARGET_FILE:mattrix>")
    add_dependencies(mattrixtty_test mattrix)
    add_test(NAME mattrix_tty COMMAND mattrixtty_test)
    set_tests_properties(mattrix_tty PROPERTIES TIMEOUT 60)
endif()

# chatd over real loopback sockets (plain TCP test listener and WebSocket).
if(BUILD_TESTING AND TARGET chatd-core)
    add_executable(chatd_test chatd_test.cpp)
    target_link_libraries(chatd_test PRIVATE mls_unit_test_main)
    target_link_libraries(chatd_test PRIVATE chatd-core)
    add_test(NAME chatd COMMAND chatd_test)
    set_tests_properties(chatd PROPERTIES TIMEOUT 60)
endif()

# Threat-model checks of the chat server (docs/CHAT_REVIEW.md): hostile clients
# over real loopback sockets. chatissues_test holds the gaps found, one suite
# each, registered as expected failures until they are fixed.
if(BUILD_TESTING AND TARGET chatd-core)
    add_executable(chatd_security_test chatd_security_test.cpp)
    target_link_libraries(chatd_security_test PRIVATE mls_unit_test_main)
    target_link_libraries(chatd_security_test PRIVATE chatd-core)
    add_test(NAME chatd_security COMMAND chatd_security_test)
    set_tests_properties(chatd_security PROPERTIES TIMEOUT 90)

    # Load and soak (docs/CHAT_REVIEW.md): CHATD_SOAK_SECONDS sets each phase.
    add_executable(chatd_soak_test chatd_soak_test.cpp)
    target_link_libraries(chatd_soak_test PRIVATE mls_unit_test_main)
    target_link_libraries(chatd_soak_test PRIVATE chatd-core)
    add_test(NAME chatd_soak COMMAND chatd_soak_test)
    set_tests_properties(chatd_soak PROPERTIES TIMEOUT 120 LABELS "soak")

    add_executable(chatissues_test chatissues_test.cpp)
    target_link_libraries(chatissues_test PRIVATE mls_unit_test_main)
    target_link_libraries(chatissues_test PRIVATE chatd-core)
    # The gaps of docs/CHAT_REVIEW.md, fixed: these must keep passing.
    foreach(issue IN ITEMS JoinBurst PendingBudget LookAlikeNames RoomBudget BanTable ReconnectChurn)
        add_test(NAME chat_fix_${issue} COMMAND chatissues_test ChatIssue${issue})
        set_tests_properties(chat_fix_${issue} PROPERTIES TIMEOUT 60)
    endforeach()
endif()

# mattrix-chat in pseudo-terminals against a real chatd.
if(BUILD_TESTING AND TARGET mattrix-chat AND TARGET ptylink AND TARGET chatd-core)
    add_executable(chatterm_test chatterm_test.cpp)
    target_link_libraries(chatterm_test PRIVATE mls_unit_test_main)
    target_link_libraries(chatterm_test PRIVATE matterm::ptylink chatd-core)
    target_compile_definitions(chatterm_test PRIVATE CHAT_BINARY="$<TARGET_FILE:mattrix-chat>")
    add_dependencies(chatterm_test mattrix-chat)
    add_test(NAME chat_terminal COMMAND chatterm_test)
    set_tests_properties(chat_terminal PROPERTIES TIMEOUT 90)
endif()

# Fuzz targets of the chat (test/fuzz/README.md): ordinary tests with a
# seed-driven driver; libFuzzer binaries with clang and -DMATTERM_FUZZ=ON
# (cmake/Warnings.cmake).
if(BUILD_TESTING AND TARGET chatd-core)
    function(matterm_chat_fuzz target test_name inputs)
        add_executable(${target} fuzz/${target}.cpp)
        target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(${target} PRIVATE chatd-core)
        if(MATTERM_FUZZ)
            target_link_options(${target} PRIVATE -fsanitize=fuzzer)
        else()
            target_sources(${target} PRIVATE fuzz/standalone_main.cpp)
            add_test(NAME ${test_name} COMMAND ${target} ${inputs})
            set_tests_properties(${test_name} PROPERTIES TIMEOUT 120)
        endif()
    endfunction()
    matterm_chat_fuzz(chatroom_fuzz chat_fuzz_room 30000)
    matterm_chat_fuzz(chatd_ws_fuzz chat_fuzz_ws 1500)
endif()
