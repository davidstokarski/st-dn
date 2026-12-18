# Whole-plugin tests: transparency, latency, noise reduction, tone, profile learning, stress, state, CPU, snapshots.
#   StDnPluginTests [--snapshot <dir>] [--render <in.wav> <out.wav> [param=value ...]]
juce_add_console_app(StDnPluginTests PRODUCT_NAME "StDnPluginTests")
target_sources(StDnPluginTests PRIVATE PluginTests.cpp Snapshots.cpp)
target_compile_features(StDnPluginTests PRIVATE cxx_std_20)
target_link_libraries(StDnPluginTests PRIVATE STDN)
target_include_directories(StDnPluginTests PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../Source")
target_include_directories(StDnPluginTests PRIVATE $<TARGET_PROPERTY:STDN,INCLUDE_DIRECTORIES>)
target_compile_definitions(StDnPluginTests PRIVATE $<TARGET_PROPERTY:STDN,COMPILE_DEFINITIONS> $<TARGET_PROPERTY:STDN,INTERFACE_COMPILE_DEFINITIONS>)
