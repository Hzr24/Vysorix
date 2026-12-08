enable_testing()

add_executable(test_adb_parser test_adb_parser.cpp)
target_link_libraries(test_adb_parser PRIVATE vysorix_core)
add_test(NAME AdbParserTest COMMAND test_adb_parser)

add_executable(test_connection_state test_connection_state.cpp)
target_link_libraries(test_connection_state PRIVATE vysorix_core)
add_test(NAME ConnectionStateTest COMMAND test_connection_state)

add_executable(test_adb_client test_adb_client.cpp)
target_link_libraries(test_adb_client PRIVATE vysorix_core)
add_test(NAME AdbClientTest COMMAND test_adb_client)

add_executable(test_adb_transport test_adb_transport.cpp)
target_link_libraries(test_adb_transport PRIVATE vysorix_transport vysorix_core Qt6::Core ws2_32)
add_test(NAME AdbTransportTest COMMAND test_adb_transport)

add_executable(test_packet_protocol test_packet_protocol.cpp)
target_link_libraries(test_packet_protocol PRIVATE vysorix_core)
add_test(NAME PacketProtocolTest COMMAND test_packet_protocol)

add_executable(test_pipeline test_pipeline.cpp)
target_link_libraries(test_pipeline PRIVATE vysorix_pipeline vysorix_core Qt6::Core)
add_test(NAME PipelineTest COMMAND test_pipeline)


