cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(custom_mesh)

target_include_directories(app PRIVATE
  src/app
  src/radio
  src/mesh
  src/test
)

target_sources(app PRIVATE
  src/app/main.c
  src/app/shell_cmds.c
  src/app/node_id.c
  src/radio/radio.c
  src/mesh/mesh.c
  src/mesh/table.c
  src/mesh/listen.c
  src/mesh/sync.c
  src/test/test_weights.c
)

# Relay testing only. Off when CONFIG_RELAY_TEST=n in prj.conf.
target_sources_ifdef(CONFIG_RELAY_TEST app PRIVATE src/test/relay_test.c)

# Sync testing only. Off when CONFIG_SYNC_TEST=n in prj.conf.
target_sources_ifdef(CONFIG_SYNC_TEST app PRIVATE src/test/sync_test.c)

# Radio timing testing only. Off when CONFIG_RADIO_TIMING_TEST=n in prj.conf.
target_sources_ifdef(CONFIG_RADIO_TIMING_TEST app PRIVATE src/test/radio_timing_test.c)

# Range testing only. Off when CONFIG_RANGE_TEST=n in prj.conf.
target_sources_ifdef(CONFIG_RANGE_TEST app PRIVATE src/test/range_test.c)
