add_executable(gargoyle_tests
        base_cache_isolated_atomic_test.cc
        blocking_spsc_queue_test.cc
        cli_test.cc
        config_test.cc
        h264_depayloader_test.cc
        sample_channel_test.cc
        spsc_ring_test.cc
        udp_receiver_test.cc
        udp_socket_test.cc
        xr_layers_test.cc
)
target_link_libraries(gargoyle_tests PRIVATE
        gargoyle_app
        gargoyle_hud
        gargoyle_net
        gargoyle_render
        gargoyle_video
        doctest
)
target_compile_definitions(gargoyle_tests PRIVATE
        DOCTEST_CONFIG_NO_EXCEPTIONS_BUT_WITH_ALL_ASSERTS
)
add_test(NAME gargoyle_tests COMMAND gargoyle_tests)
