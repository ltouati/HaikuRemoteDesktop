add_library(virtual_input_server_addon SHARED VirtualMouse.cpp)

# Link against BeAPI
target_link_libraries(virtual_input_server_addon be)

# Haiku Add-on specific flags
target_compile_options(virtual_input_server_addon PRIVATE -fPIC -fstack-protector-strong -Wformat -Wformat-security)
target_link_options(virtual_input_server_addon PRIVATE -Wl,-z,relro,-z,now,-z,noexecstack)

# Install location (internal variable, used by install script later)
set_target_properties(virtual_input_server_addon PROPERTIES PREFIX "")