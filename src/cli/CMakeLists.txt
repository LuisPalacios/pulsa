# pulsa: the command-line program, a thin layer over the core (design, section 3.1).
add_executable(pulsa main.cpp)
target_link_libraries(pulsa PRIVATE pulsa-core pulsa_warnings)
