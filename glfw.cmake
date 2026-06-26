# this target guard exists so that if glfw was previously built by another
# project in the hierarchy it won't be redundantly built
if (TARGET glfw)
    message(STATUS "Found glfw")
else()
    message(STATUS "Installing glfw")

    # glfw is vendored as a git submodule at libs/glfw (run
    # `git submodule update --init` to populate it).
    set(glfw_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/libs/glfw)
    set(glfw_BINARY_DIR ${CMAKE_BINARY_DIR}/_deps/glfw-build)

    set(BUILD_SHARED_LIBS OFF CACHE INTERNAL "shared")
    set(GLFW_BUILD_EXAMPLES OFF CACHE INTERNAL "glfw examples")
    set(GLFW_BUILD_TESTS OFF CACHE INTERNAL "glfw tests")
    set(GLFW_BUILD_DOCS OFF CACHE INTERNAL "glfw docs")
    set(GLFW_INSTALL ON CACHE INTERNAL "glfw install")
    set(GLFW_VULKAN_STATIC OFF CACHE INTERNAL "glfw vulkan") # "Assume the Vulkan loader is linked with the application"
    add_subdirectory(${glfw_SOURCE_DIR} ${glfw_BINARY_DIR})
endif()

