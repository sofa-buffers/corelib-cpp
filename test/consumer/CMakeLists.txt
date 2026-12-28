# Builds the corelib the way a user's project does: as a subdirectory (what
# FetchContent does) or as an installed package. Driven by run.sh.
cmake_minimum_required(VERSION 3.12)
project(sofab_consumer LANGUAGES CXX)

if(CONSUMER_INSTALLED)
    find_package(sofa-buffers-corelib-cpp CONFIG REQUIRED)
else()
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../.. sofab)
endif()

# No standard is set here: the target has to bring C++20 itself.
add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE sofa-buffers::corelib)
