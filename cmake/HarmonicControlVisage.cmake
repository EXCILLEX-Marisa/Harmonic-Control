include(FetchContent)

set(hc_visage_revision f5b629238771bdb3e0d7d0a5b9485431b71e5472)
if(HC_VISAGE_SOURCE_DIR)
    find_package(Git REQUIRED)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${HC_VISAGE_SOURCE_DIR}" rev-parse HEAD
        OUTPUT_VARIABLE hc_visage_head OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    if(NOT hc_visage_head STREQUAL hc_visage_revision)
        message(FATAL_ERROR "HC_VISAGE_SOURCE_DIR must point at ${hc_visage_revision}")
    endif()
    FetchContent_Declare(visage SOURCE_DIR "${HC_VISAGE_SOURCE_DIR}")
else()
    FetchContent_Declare(visage
        GIT_REPOSITORY https://github.com/VitalAudio/visage.git
        GIT_TAG ${hc_visage_revision})
endif()
FetchContent_MakeAvailable(visage)

# Instrument the actual device and swap-chain result in a build-local source.
set(hc_backend_original "${visage_SOURCE_DIR}/visage_graphics/gpu/gpu_d3d11.cpp")
set(hc_backend "${CMAKE_CURRENT_BINARY_DIR}/hc_visage_gpu_d3d11.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${hc_backend_original}")
file(READ "${hc_backend_original}" hc_backend_code)
function(hc_instrument_backend anchor replacement)
    string(FIND "${hc_backend_code}" "${anchor}" position)
    if(position LESS 0)
        message(FATAL_ERROR "Harmonic Control Visage instrumentation anchor missing: ${anchor}")
    endif()
    string(REPLACE "${anchor}" "${replacement}" patched "${hc_backend_code}")
    set(hc_backend_code "${patched}" PARENT_SCOPE)
endfunction()
hc_instrument_backend("namespace visage::gpu {" [=[
extern "C" void hcVisagePresent(void*, bool, const wchar_t*, long);
namespace visage::gpu {]=])
hc_instrument_backend("hr = createDevice(D3D_DRIVER_TYPE_WARP, flags, kFeatureLevels, 2);"
    "hardware_device_ = false;\n        hr = createDevice(D3D_DRIVER_TYPE_WARP, flags, kFeatureLevels, 2);")
hc_instrument_backend(
    "if (SUCCEEDED(adapter->GetDesc(&adapter_desc)))\n          basic_render_adapter_ = adapter_desc.VendorId == 0x1414 && adapter_desc.DeviceId == 0x8c;"
    "if (SUCCEEDED(adapter->GetDesc(&adapter_desc))) {\n          basic_render_adapter_ = adapter_desc.VendorId == 0x1414 && adapter_desc.DeviceId == 0x8c;\n          adapter_name_ = adapter_desc.Description;\n        }")
hc_instrument_backend("HRESULT hr = frame_buffer.second.swap_chain->Present1(sync_interval, present_flags, &parameters);"
    "HRESULT hr = frame_buffer.second.swap_chain->Present1(sync_interval, present_flags, &parameters);\n        hcVisagePresent(frame_buffer.second.window, hardware_device_ && !basic_render_adapter_, adapter_name_.c_str(), hr);")
hc_instrument_backend("if (!device_lost_.exchange(true)) {\n        char message[96];"
    "if (!device_lost_.exchange(true)) {\n        for (const auto& frame : frame_buffers_)\n          hcVisagePresent(frame.second.window, hardware_device_ && !basic_render_adapter_, adapter_name_.c_str(), hr);\n        char message[96];")
hc_instrument_backend("bool basic_render_adapter_ = false;"
    "bool basic_render_adapter_ = false;\n    bool hardware_device_ = true;\n    std::wstring adapter_name_;")
file(CONFIGURE OUTPUT "${hc_backend}" CONTENT "${hc_backend_code}" @ONLY)
get_target_property(hc_graphics_sources VisageGraphics SOURCES)
list(REMOVE_ITEM hc_graphics_sources gpu/gpu_d3d11.cpp)
set_property(TARGET VisageGraphics PROPERTY SOURCES "${hc_graphics_sources}")
target_sources(VisageGraphics PRIVATE "${hc_backend}")
target_include_directories(VisageGraphics PRIVATE "${visage_SOURCE_DIR}/visage_graphics/gpu")

add_library(HarmonicControlVisage STATIC Source/harmonic_product/ui/HarmonicVisage.cpp)
target_compile_features(HarmonicControlVisage PRIVATE cxx_std_20)
target_compile_definitions(HarmonicControlVisage PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(HarmonicControlVisage PRIVATE visage LimiterFonts)
if(MSVC)
    target_compile_options(HarmonicControlVisage PRIVATE /utf-8 /W4 /permissive-)
endif()
target_compile_definitions(HarmonicControl PUBLIC HC_ENABLE_VISAGE=1)
target_sources(HarmonicControl PRIVATE Source/harmonic_product/ui/HarmonicVisageEditor.cpp)
target_link_libraries(HarmonicControl PRIVATE HarmonicControlVisage)
