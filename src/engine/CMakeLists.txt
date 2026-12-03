cmake_minimum_required(VERSION 3.15)

project(whazabi_engine)
file(GLOB_RECURSE sources CONFIGURE_DEPENDS *.cpp *.h)
# material/ is its own library (whazabi_material), see material/CMakeLists.txt.
list(FILTER sources EXCLUDE REGEX "/material/")

add_library(${PROJECT_NAME} ${sources})

target_include_directories(${PROJECT_NAME} PUBLIC ${CMAKE_CURRENT_LIST_DIR}/../)
target_compile_features(${PROJECT_NAME} PUBLIC cxx_std_20)
set_target_properties(${PROJECT_NAME} PROPERTIES CXX_STANDARD 20)
target_link_libraries(${PROJECT_NAME} PUBLIC
    whazabi_core
    # MaterialX materials: generation in Sync, glTF documents in GLTFLoader.
    whazabi_material
    PRIVATE
    fastgltf::fastgltf 
    glfw
    imgui::imgui
)

# Add Stb include directories
target_include_directories(${PROJECT_NAME} PRIVATE ${Stb_INCLUDE_DIR})

if(WIN_MANAGER STREQUAL "Win32")
  target_compile_definitions(${PROJECT_NAME} PUBLIC USE_WIN32)
elseif(WIN_MANAGER STREQUAL "Wayland")
  target_compile_definitions(${PROJECT_NAME} PUBLIC USE_WAYLAND)
elseif(WIN_MANAGER STREQUAL "X11")
  target_compile_definitions(${PROJECT_NAME} PUBLIC USE_X11)
endif()

set_target_properties(${PROJECT_NAME} PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_subdirectory(material)
