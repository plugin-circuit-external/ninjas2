# What reads the samples. The submodules are the originals' releases, of which only the decoders are used: libsndfile 1.2.2 instead of
# the 1.0.28 in deps/, because of its fixes for damaged files. Also built natively by tests, so nothing here is WebAssembly's.
foreach(name ogg vorbis flac)
    set(${name} "${CMAKE_CURRENT_LIST_DIR}/${name}")
endforeach()
set(sndfile "${CMAKE_CURRENT_LIST_DIR}/libsndfile")
set(ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
set(AUBIO "${ROOT}/aubio/src")
set(SAMPLERATE "${ROOT}/deps/libsamplerate-master/src")

file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ogg/config_types.h" CONTENT
"#include <stdint.h>
typedef int16_t ogg_int16_t;
typedef uint16_t ogg_uint16_t;
typedef int32_t ogg_int32_t;
typedef uint32_t ogg_uint32_t;
typedef int64_t ogg_int64_t;
typedef uint64_t ogg_uint64_t;
")

function(library name)
    add_library(${name} STATIC ${ARGN})
    target_compile_options(${name} PRIVATE -w ${CIRCUIT_FORGE_COMPILE_OPTIONS})
    target_compile_definitions(${name} PRIVATE HAVE_CONFIG_H)
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_LIST_DIR}") # config.h
endfunction()

library(ninjas_ogg "${ogg}/src/bitwise.c" "${ogg}/src/framing.c")
target_include_directories(ninjas_ogg PUBLIC "${ogg}/include" "${CMAKE_CURRENT_BINARY_DIR}")

set(sources analysis bitrate block codebook envelope floor0 floor1 info lookup lpc lsp mapping0 mdct psy registry res0 sharedbook
    smallft synthesis window)
list(TRANSFORM sources REPLACE "(.+)" "${vorbis}/lib/\\1.c")
library(ninjas_vorbis ${sources})
target_include_directories(ninjas_vorbis PUBLIC "${vorbis}/include")
target_link_libraries(ninjas_vorbis PUBLIC ninjas_ogg)

set(sources bitmath bitreader bitwriter cpu crc fixed float format lpc md5 memory ogg_decoder_aspect ogg_encoder_aspect ogg_helper
    ogg_mapping metadata_object stream_decoder stream_encoder stream_encoder_framing window)
list(TRANSFORM sources REPLACE "(.+)" "${flac}/src/libFLAC/\\1.c")
library(ninjas_flac ${sources})
target_include_directories(ninjas_flac PUBLIC "${flac}/include" PRIVATE "${flac}/src/libFLAC/include")
target_compile_definitions(ninjas_flac PUBLIC FLAC__NO_DLL PRIVATE PACKAGE_VERSION="1.5.0")
target_link_libraries(ninjas_flac PUBLIC ninjas_ogg)

file(GLOB sources "${sndfile}/src/*.c" "${sndfile}/src/ALAC/*.c" "${sndfile}/src/G72x/*.c" "${sndfile}/src/GSM610/*.c")
list(FILTER sources EXCLUDE REGEX "/(test_.*|g72x_test|ogg_opus|macos|new)\\.c$")
library(ninjas_sndfile ${sources} left-out.c)
target_include_directories(ninjas_sndfile PUBLIC "${sndfile}/include" PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${sndfile}/src")
target_compile_definitions(ninjas_sndfile PRIVATE PACKAGE="libsndfile" VERSION="1.2.2" PACKAGE_NAME="libsndfile" PACKAGE_VERSION="1.2.2")
target_link_libraries(ninjas_sndfile PUBLIC ninjas_vorbis ninjas_flac)

library(ninjas_samplerate "${SAMPLERATE}/samplerate.c" "${SAMPLERATE}/src_linear.c" "${SAMPLERATE}/src_sinc.c" "${SAMPLERATE}/src_zoh.c")
target_include_directories(ninjas_samplerate PUBLIC "${SAMPLERATE}")
target_compile_definitions(ninjas_samplerate PRIVATE PACKAGE="libsamplerate" VERSION="0.1.9")

# Only its onset detection
set(sources cvec fmat fvec lvec mathutils vecutils onset/onset onset/peakpicker spectral/awhitening spectral/fft spectral/ooura_fft8g
    spectral/phasevoc spectral/specdesc spectral/statistics temporal/biquad temporal/filter utils/hist utils/log utils/scale)
list(TRANSFORM sources REPLACE "(.+)" "${AUBIO}/\\1.c")
library(ninjas_aubio ${sources})
target_include_directories(ninjas_aubio PUBLIC "${AUBIO}")

add_library(ninjas_libraries INTERFACE)
target_link_libraries(ninjas_libraries INTERFACE ninjas_sndfile ninjas_samplerate ninjas_aubio)
