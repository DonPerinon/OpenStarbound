INCLUDE_DIRECTORIES (
    ${STAR_EXTERN_INCLUDES}
    ${STAR_CORE_INCLUDES}
    ${STAR_BASE_INCLUDES}
    ${STAR_PLATFORM_INCLUDES}
    ${STAR_GAME_INCLUDES}
  )

# merchant_price_test.cpp includes the header-only MerchantPricing functions from
# the frontend; the GUI include variables are not set yet at this point, so the
# directories are listed directly (headers only, nothing GUI is linked).
SET_SOURCE_FILES_PROPERTIES (merchant_price_test.cpp PROPERTIES INCLUDE_DIRECTORIES
    "${PROJECT_SOURCE_DIR}/application;${PROJECT_SOURCE_DIR}/rendering;${PROJECT_SOURCE_DIR}/windowing;${PROJECT_SOURCE_DIR}/frontend")

# Add top-level test directory so  gtest-all.cc can find its own include file
INCLUDE_DIRECTORIES (.)

# sb2: F14 pure canvas layer module (no renderer dependency) is tested in core_tests
INCLUDE_DIRECTORIES (${PROJECT_SOURCE_DIR}/windowing)

SET (star_core_tests_SOURCES
      gtest/gtest-all.cc

      core_tests_main.cpp

      algorithm_test.cpp
      block_allocator_test.cpp
      blocks_along_line_test.cpp
      btree_database_test.cpp
      btree_test.cpp
      canvas_layer_test.cpp
      ${PROJECT_SOURCE_DIR}/windowing/StarCanvasLayer.cpp
      byte_array_test.cpp
      clock_test.cpp
      color_test.cpp
      image_test.cpp
      container_test.cpp
      encode_test.cpp
      file_test.cpp
      hash_test.cpp
      host_address_test.cpp
      ref_ptr_test.cpp
      json_test.cpp
      flat_hash_test.cpp
      formatted_json_test.cpp
      line_test.cpp
      lua_test.cpp
      lua_json_test.cpp
      math_test.cpp
      multi_table_test.cpp
      net_states_test.cpp
      ordered_map_test.cpp
      ordered_set_test.cpp
      periodic_test.cpp
      poly_test.cpp
      random_test.cpp
      rect_test.cpp
      sb2_merchant_button_test.cpp
      serialization_test.cpp
      static_vector_test.cpp
      small_vector_test.cpp
      sha_test.cpp
      shell_parse.cpp
      string_test.cpp
      sb2_merchant_quantity_test.cpp
      sb2_save_throttle_test.cpp
      strong_typedef_test.cpp
      thread_test.cpp
      worker_pool_test.cpp
      variant_test.cpp
      vlq_test.cpp
    )
ADD_EXECUTABLE (core_tests
  $<TARGET_OBJECTS:star_extern> $<TARGET_OBJECTS:star_core>
  ${star_core_tests_SOURCES})
TARGET_LINK_LIBRARIES (core_tests ${STAR_EXT_LIBS})
ADD_TEST (NAME core_tests WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY} COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/core_tests)

SET (star_game_tests_SOURCES
      gtest/gtest-all.cc

      game_tests_main.cpp

      StarTestUniverse.cpp
      assets_test.cpp
      function_test.cpp
      item_test.cpp
      merchant_price_test.cpp
      mod_storage_test.cpp
      sb2_mod_storage_limit_test.cpp
      power_grid_test.cpp
      fluid_grid_test.cpp
      force_field_test.cpp
      root_test.cpp
      sb2_strings_test.cpp
      sb2_export_writer_test.cpp
      sb2_script_timing_test.cpp
      server_test.cpp
      spawn_test.cpp
      stat_test.cpp
      tile_array_test.cpp
      world_geometry_test.cpp
      universe_connection_test.cpp
      universe_broadcast_test.cpp
      sb2_entity_death_test.cpp
      sb2_world_environment_test.cpp
      sb2_world_conversion_test.cpp
      sb2_system_unknown_objects_test.cpp
      sb2_world_unknown_entities_test.cpp
      sb2_entity_dormancy_test.cpp
      sb2_world_backup_test.cpp
      sb2_dungeon_sites_test.cpp
      weather_domain_test.cpp
      weather_test.cpp
    )
ADD_EXECUTABLE (game_tests
  $<TARGET_OBJECTS:star_extern> $<TARGET_OBJECTS:star_core> $<TARGET_OBJECTS:star_base> $<TARGET_OBJECTS:star_game>
  ${star_game_tests_SOURCES})
TARGET_LINK_LIBRARIES (game_tests ${STAR_EXT_LIBS})
ADD_TEST (NAME game_tests WORKING_DIRECTORY ${CMAKE_RUNTIME_OUTPUT_DIRECTORY} COMMAND ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/game_tests)

SET_TESTS_PROPERTIES(core_tests PROPERTIES
                     LABELS "NoAssets")
