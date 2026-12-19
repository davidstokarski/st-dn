# Whole-plugin tests: transparency, latency, noise reduction, tone, profile learning, stress, state, sessions of the
# released version, CPU, snapshots.
#   StDnPluginTests [--state-compat] [--snapshot <dir>] [--render <in.wav> <out.wav> [param=value ...]]
juce_add_console_app(StDnPluginTests PRODUCT_NAME "StDnPluginTests")
target_sources(StDnPluginTests PRIVATE PluginTests.cpp Snapshots.cpp StateCompat.cpp)
target_compile_features(StDnPluginTests PRIVATE cxx_std_20)
target_link_libraries(StDnPluginTests PRIVATE STDN)
target_include_directories(StDnPluginTests PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../Source")
target_include_directories(StDnPluginTests PRIVATE $<TARGET_PROPERTY:STDN,INCLUDE_DIRECTORIES>)
target_compile_definitions(StDnPluginTests PRIVATE $<TARGET_PROPERTY:STDN,COMPILE_DEFINITIONS> $<TARGET_PROPERTY:STDN,INTERFACE_COMPILE_DEFINITIONS>)

# sessions and references of the released version (see fixtures/README.md), embedded so the tool runs anywhere
file(GLOB STDN_STATE_FIXTURES CONFIGURE_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/fixtures/*.gz" "${CMAKE_CURRENT_LIST_DIR}/fixtures/*.zip")
juce_add_binary_data(StDnStateFixtures HEADER_NAME "StateFixtures.h" NAMESPACE "StateFixtures" SOURCES ${STDN_STATE_FIXTURES})
target_link_libraries(StDnPluginTests PRIVATE StDnStateFixtures)

if(APPLE)
    target_link_libraries(StDnPluginTests PRIVATE "-framework AudioToolbox")
endif()
