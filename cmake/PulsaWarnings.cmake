# Warnings for Pulsa's own targets, as errors. Third-party targets do not link this.
add_library(pulsa_warnings INTERFACE)

if(MSVC)
  # /Zc:__cplusplus makes __cplusplus tell the truth (design, section 4.5).
  target_compile_options(pulsa_warnings INTERFACE /W4 /WX /permissive- /utf-8 /EHsc /Zc:__cplusplus)
else()
  target_compile_options(pulsa_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Werror)
endif()
