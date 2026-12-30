# Ninjas 2 as a WCLAP, see docs/dpf.md in circuit-forge
cmake_minimum_required(VERSION 3.25)
project(ninjas2 VERSION 0.2.0 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CIRCUIT_FORGE "${CMAKE_CURRENT_LIST_DIR}/../../circuit-forge" CACHE PATH "circuit-forge checkout")

set(SRC "${CMAKE_CURRENT_LIST_DIR}/../plugins/Ninjas2")
set(CIRCUIT_FORGE_DPF "${CMAKE_CURRENT_LIST_DIR}/../dpf")
include("${CIRCUIT_FORGE}/cmake/circuit-forge-dpf.cmake")

set(BUNDLE "${CMAKE_BINARY_DIR}/ninjas2.wclap")
add_executable(ninjas2)
target_compile_definitions(ninjas2 PRIVATE DGL_USE_FILE_BROWSER)
target_compile_options(ninjas2 PRIVATE -Wno-deprecated-declarations)

if(EMSCRIPTEN)
    set(widgets WolfWidget NanoSwitch RemoveDCSwitch NanoButton NanoKnob VolumeKnob LabelBox LabelContainer BipolarModeSwitch
        GlowingLabelsBox SpinBox NanoSpinBox TextButton PlayModeSwitch StateSwitch PianoKeyboard)
    list(TRANSFORM widgets REPLACE "(.+)" "${SRC}/Widgets/src/\\1.cpp")
    target_sources(ninjas2 PRIVATE ${widgets} "${SRC}/Utils/src/Mathf.cpp" "${SRC}/Structures/src/Animation.cpp"
        "${SRC}/Structures/src/Layout.cpp" "${SRC}/Resources/fonts.cpp" "${SRC}/Ninjas2UI.cpp" "${SRC}/Ninjas2Resources.cpp")
    target_include_directories(ninjas2 PRIVATE "${SRC}" "${SRC}/Widgets" "${SRC}/Utils" "${SRC}/Structures"
        "${CMAKE_CURRENT_LIST_DIR}/../aubio/src")
    circuit_forge_dpf_editor(ninjas2 BUNDLE "${BUNDLE}" INFO "${SRC}")
else()
    add_subdirectory(libraries)
    target_sources(ninjas2 PRIVATE module.cpp "${SRC}/Ninjas2Plugin.cpp")
    target_link_libraries(ninjas2 PRIVATE ninjas_libraries)
    target_compile_definitions(ninjas2 PRIVATE WCLAP_DPF_VERSION="${PROJECT_VERSION}"
        WCLAP_DPF_DESCRIPTION="Sample slicer: cuts a sample into pieces and plays them from the keyboard")
    circuit_forge_memfs(ninjas2) # libsndfile can open files, though the plugin never asks it to
    circuit_forge_dpf_module(ninjas2 BUNDLE "${BUNDLE}" INFO "${SRC}")
endif()
