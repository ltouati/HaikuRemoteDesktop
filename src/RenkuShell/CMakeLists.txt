set(CMAKE_CXX_STANDARD 17)

function(add_renku_plugin target_name mode_val)
    add_executable(${target_name} RenkuPluginMain.cpp)
    target_compile_definitions(${target_name} PRIVATE PLUGIN_MODE=${mode_val})
    target_compile_options(${target_name} PRIVATE -fstack-protector-strong -Wformat -Wformat-security)
    target_link_libraries(${target_name} PRIVATE be)
    target_link_options(${target_name} PRIVATE -Wl,-z,relro,-z,now,-z,noexecstack)
endfunction()

add_renku_plugin(renku_ds_toggle   1)
add_renku_plugin(renku_ds_url      2)
add_renku_plugin(renku_ds_today    3)
add_renku_plugin(renku_ds_notifier 4)
