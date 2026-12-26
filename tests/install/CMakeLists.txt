cmake_minimum_required(VERSION 3.21)
project(QuirewiseXpsQwirInstalledConsumer LANGUAGES C)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
find_package(QuirewiseXpsQwir CONFIG REQUIRED)
find_package(QuirewiseRender CONFIG REQUIRED)
add_executable(xps_qwir_install_consumer consumer.c)
target_link_libraries(xps_qwir_install_consumer PRIVATE
    Quirewise::XpsQwir Quirewise::Render)
