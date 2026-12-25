idf_component_register(INCLUDE_DIRS "libmicroros/include")
add_prebuilt_library(ros_archive "${CMAKE_CURRENT_LIST_DIR}/libmicroros/libmicroros.a")
target_link_libraries(${COMPONENT_LIB} INTERFACE ros_archive)
