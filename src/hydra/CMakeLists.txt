# Hydra Render Delegate CMakeLists.txt
project(hdWolfi)
# Find all source files in the hydra directory
file(GLOB_RECURSE HYDRA_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
)

file(GLOB_RECURSE HYDRA_HEADERS
    "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
)

# Create the hydra render delegate library
add_library(${PROJECT_NAME} SHARED ${HYDRA_SOURCES} ${HYDRA_HEADERS})

# Set C++ standard
set_property(TARGET ${PROJECT_NAME} PROPERTY CXX_STANDARD 17)
set_property(TARGET ${PROJECT_NAME} PROPERTY CXX_STANDARD_REQUIRED ON)

# Include directories
target_include_directories(${PROJECT_NAME} 
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${PXR_INCLUDE_DIRS}
    PRIVATE
        ${CMAKE_SOURCE_DIR}/src/core
        ${CMAKE_SOURCE_DIR}/src/engine
)

# Link USD/Hydra libraries
target_link_libraries(${PROJECT_NAME}
    PUBLIC
        pxr::hd
        pxr::usd
    PRIVATE
        # Link to your core renderer libraries if needed
        # core_renderer
        # engine_renderer
)

# Set preprocessor definitions
target_compile_definitions(${PROJECT_NAME}
    PRIVATE
        # USD/Hydra definitions
        PXR_PYTHON_SUPPORT_ENABLED=0
        NOMINMAX
        _USE_MATH_DEFINES
        # Windows specific
        $<$<PLATFORM_ID:Windows>:WIN32_LEAN_AND_MEAN>
        $<$<PLATFORM_ID:Windows>:UNICODE>
        $<$<PLATFORM_ID:Windows>:_UNICODE>
)

# Set compiler-specific options
if(MSVC)
    target_compile_options(${PROJECT_NAME} PRIVATE
        /W3
        /wd4996  # Disable deprecated function warnings
        /wd4244  # Disable conversion warnings
        /wd4267  # Disable size_t conversion warnings
        /permissive-  # Enable standards conformance
    )
    
    # Set runtime library
    set_property(TARGET ${PROJECT_NAME} PROPERTY
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

# Set output directories
set_target_properties(${PROJECT_NAME} PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
    LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib
    ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib
)

# Install targets
install(TARGETS ${PROJECT_NAME}
    RUNTIME DESTINATION bin
    LIBRARY DESTINATION lib
    ARCHIVE DESTINATION lib
)

install(FILES ${HYDRA_HEADERS}
    DESTINATION include/hydra
)

# Create a plugin info file for USD plugin discovery
set(PLUGIN_INFO_FILE "${CMAKE_CURRENT_BINARY_DIR}/plugInfo.json")
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/plugInfo.json.in"
    "${PLUGIN_INFO_FILE}"
    @ONLY
)

# Install the plugin info file
install(FILES "${PLUGIN_INFO_FILE}"
    DESTINATION lib/usd/${PROJECT_NAME}/resources
)