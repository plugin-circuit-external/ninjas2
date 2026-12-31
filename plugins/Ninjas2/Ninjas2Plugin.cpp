/*
 * Copyright (C) 2018-2019 Rob van den Berg <rghvdberg at gmail dot org>
 *
 * This file is part of Ninjas2
 *
 * Nnjas2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Ninjas2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with Ninjas2.  If not, see <https://www.gnu.org/licenses/>.
 */


#include "DistrhoPlugin.hpp"
#include "Ninjas2Plugin.hpp"
#include <sndfile.hh>
#include <vector>
#include <iostream>
#include <string>
#include <limits>
#include <algorithm>
#include <samplerate.h>
#include "aubio.h"
#include <stdio.h>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
//#include <cerrno>
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_FLOAT_OUTPUT
#define MINIMP3_NO_STDIO
#include "minimp3_ex.h"

#include "DistrhoPluginInfo.h"
#include "extra/Base64.hpp"

START_NAMESPACE_DISTRHO

namespace
{
constexpr size_t maxFileSize = 64 << 20;
constexpr double maxSamples = 1 << 26; // of all channels: 256 MB
constexpr long maxPosition = 1 << 28;

// for libsndfile: a file in memory
struct MemoryFile
{
    const std::vector<uint8_t>& contents;
    sf_count_t position;
};

SF_VIRTUAL_IO memoryIo = {
    [] ( void* user ) { return ( sf_count_t ) static_cast<MemoryFile*> ( user )->contents.size(); },
    [] ( sf_count_t offset, int whence, void* user ) {
        auto& file = *static_cast<MemoryFile*> ( user );
        const sf_count_t size = file.contents.size();
        file.position = std::max<sf_count_t> ( 0, std::min ( size, offset + ( whence == SEEK_SET ? 0 : whence == SEEK_CUR ? file.position : size ) ) );
        return file.position;
    },
    [] ( void* target, sf_count_t count, void* user ) {
        auto& file = *static_cast<MemoryFile*> ( user );
        count = std::max<sf_count_t> ( 0, std::min<sf_count_t> ( count, file.contents.size() - file.position ) );
        std::memcpy ( target, file.contents.data() + file.position, count );
        file.position += count;
        return count;
    },
    [] ( const void*, sf_count_t, void* ) { return ( sf_count_t ) 0; },
    [] ( void* user ) { return static_cast<MemoryFile*> ( user )->position; }
};

int toNumber ( const char* text, int low, int high )
{
    return std::max<long> ( low, std::min<long> ( high, std::strtol ( text, nullptr, 10 ) ) );
}

float toRange ( float value, float low, float high )
{
    return value >= low ? std::min ( value, high ) : low; // NaN, too
}
}

// -----------------------------------------------------------------------------------------------------------


// constructor
NinjasPlugin::NinjasPlugin()
    : Plugin ( paramCount, 0, stateCount ) // parameters, programs (presets) , states
{
    // pitchbend
    pitchbend       = 8192 ;  // center
    pitchbendDepth = 24 ;
    pitchbendStep  = 16384.0f / pitchbendDepth;

    //
    gain = 1.0f;
    filepath = "";
    bypass   = true;

    lostEvents = false;
    active = false;
    sliceRate = getSampleRate();
    onsetsWanted = notesPlayed = 0;
    onsetsDone = samplesLoaded = programsLoaded = 0;

    // slices
    slicemode    = RAW;
    sliceSensitivity = 0.5;

    samplerate = getSampleRate();
    sampleChannels = 1;
    sampleSize = 0;

    std::fill_n ( voices,128,Voice() );
    
    // Program Grid
    std::fill_n ( p_Grid, 16, 0 );
    p_Grid[0] = 1;
    programNumber = 0;
    programGrid=0;
    
    sig_SampleLoaded = false;
    sig_LoadProgram = false;
    sig_currentSlice = -1;
    
    // init mixer
    mixer.leftChannel = 0.0f;
    mixer.rightChannel = 0.0f;
    mixer.samples = 0;

    initPrograms();
}

// Init

void NinjasPlugin::initParameter ( uint32_t index, Parameter& parameter )
{
    switch ( index ) {
    case paramProgramNumber: {
        parameter.hints = kParameterIsOutput;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 15.0f;
        parameter.name   = "programNumber (output)";
        parameter.symbol  = "programNumberOut";
        break;
    }
    case paramSigSampleLoaded: {
        parameter.hints = kParameterIsOutput|kParameterIsBoolean;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name = "sampleLoaded";
        parameter.symbol = "sampleLoaded";
        break;
    }
    case paramSigLoadProgram: {
        parameter.hints = kParameterIsOutput|kParameterIsBoolean;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name = "sigLoadProgram";
        parameter.symbol = "sigLoadProgram";
        break;
    }
    case paramCurrentSlice: {
        parameter.hints = kParameterIsOutput|kParameterIsInteger;
        parameter.ranges.def = -1.0f;
        parameter.ranges.min = -1.0f;
        parameter.ranges.max = 127.0f;
        parameter.name   = "Current Slice (output)";
        parameter.symbol  = "currentSlice";
        break;
    }
    case paramNumberOfSlices: {
        parameter.hints      = kParameterIsAutomable|kParameterIsInteger;
        parameter.ranges.def = 1.0f;
        parameter.ranges.min = 1.0f;
        parameter.ranges.max = 128.0f;
        parameter.name   = "Slices";
        parameter.symbol  = "number_of_slices";
        parameter.midiCC = 102;
        break;
    }
    case paramAttack: {
        parameter.hints      = kParameterIsAutomable ;
        parameter.ranges.def = 0.001f;
        parameter.ranges.min = 0.001f;
        parameter.ranges.max = 1.0f;
        parameter.name   = "Attack";
        parameter.symbol = "attack";
        parameter.midiCC = 103;
        break;
    }
    case paramDecay: {
        parameter.hints      = kParameterIsAutomable ;
        parameter.ranges.def = 0.001f;
        parameter.ranges.min = 0.001f;
        parameter.ranges.max = 1.0f;
        parameter.name   = "Decay";
        parameter.symbol =  "decay";
        parameter.midiCC = 104;
        break;
    }
    case paramSustain: {
        parameter.hints      = kParameterIsAutomable ;
        parameter.ranges.def = 1.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name = "Sustain";
        parameter.symbol = "sustain";
        // parameter.midiCC = 105;
        break;
    }
    case paramRelease: {
        parameter.hints      = kParameterIsAutomable ;
        parameter.ranges.def = 0.001f;
        parameter.ranges.min = 0.001f;
        parameter.ranges.max = 1.0f;
        parameter.name   = "Release";
        parameter.symbol = "release";
        parameter.midiCC = 106;
        break;
    }
    case paramPlayMode: {
        parameter.hints = kParameterIsAutomable|kParameterIsInteger;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 3.0f;
        parameter.enumValues.count = 4;
        parameter.enumValues.restrictedMode = true;
        parameter.enumValues.values = new ParameterEnumerationValue[4] {
            ParameterEnumerationValue ( 0.0f,"One Shot Forward" ),
            ParameterEnumerationValue ( 1.0f,"One Shot Reverse" ),
            ParameterEnumerationValue ( 2.0f,"Loop Forward" ),
            ParameterEnumerationValue ( 3.0f,"Loop Reverse" )
        };

        parameter.name = "Play Mode";
        parameter.symbol = "playmode";
        break;
    }
    case paramLoadSample: {
        parameter.hints = kParameterIsAutomable|kParameterIsBoolean;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name   = "Load Sample";
        parameter.symbol  = "load";
        break;
    }
    case paramSliceMode: {
        parameter.hints = kParameterIsAutomable|kParameterIsInteger;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name   = "Slice Mode";
        parameter.symbol  = "slicemode";
        parameter.midiCC = 111;
        break;
    }
    case paramSliceSensitivity: {
        parameter.hints = kParameterIsAutomable;
        parameter.ranges.def = 0.5f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name = "Slice Onset Detection Sensitivity";
        parameter.symbol = "sliceSensitivity";
        break;
    }
    case paramProgramGrid: {
        parameter.hints = kParameterIsInteger|kParameterIsInteger; // FIXME not automate ?? is this the correct way of operation
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 65535.0f; // 16 bits
        parameter.name = "Program Grid";
        parameter.symbol = "programGrid";
        break;
    }
    case paramPitchbendDepth: {
        parameter.hints = kParameterIsAutomable|kParameterIsInteger;
        parameter.ranges.def = 12.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 12.0f;
        parameter.name = "Pitchbend Depth";
        parameter.symbol = "pitchbendDepth";
        break;
    }
    case paramOneShotForward: {
        parameter.hints = kParameterIsBoolean;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name = "One Shot Forward";
        parameter.symbol = "OneShotForward";
        break;
    }
    case paramOneShotReverse: {
        parameter.hints = kParameterIsBoolean;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name = "One Shot Reverse";
        parameter.symbol = "OneShotReverse";
        break;
    }
    case paramLoopForward: {
        parameter.hints = kParameterIsBoolean;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name = "Loop Forward";
        parameter.symbol = "LoopForward";
        break;
    }
    case paramLoopReverse: {
        parameter.hints = kParameterIsBoolean;
        parameter.ranges.def = 0.0f;
        parameter.ranges.min = 0.0f;
        parameter.ranges.max = 1.0f;
        parameter.name = "Loop Reverse";
        parameter.symbol = "LoopReverse";

        break;
    }
    default: {
        printf ( "unexpected parameter %i \n",index );
        parameter.name = "describe it";
        parameter.symbol = "describeIt";
    }
    }
}

void NinjasPlugin::initState ( uint32_t index, State& state )
{
    String& stateKey = state.key;
    String& defaultStateValue = state.defaultValue;
    switch ( index ) {
    case stateFilepathFromUi: {
        stateKey ="filepathFromUI";
        defaultStateValue = String ( filepath.c_str() );
        break;
    }
    case statePathFromState: {
        stateKey ="filepathFromState";
        defaultStateValue = String ( filepath.c_str() );
        break;
    }
    case stateSlices: {
        stateKey = "slices";
        defaultStateValue = "empty";
        break;
    }
    case stateStoreProgram: {
        stateKey = "storeProgram";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram00: {
        stateKey = "program00";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram01: {
        stateKey = "program01";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram02: {
        stateKey = "program02";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram03: {
        stateKey = "program03";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram04: {
        stateKey = "program04";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram05: {
        stateKey = "program05";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram06: {
        stateKey = "program06";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram07: {
        stateKey = "program07";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram08: {
        stateKey = "program08";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram09: {
        stateKey = "program09";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram10: {
        stateKey = "program10";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram11: {
        stateKey = "program11";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram12: {
        stateKey = "program12";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram13: {
        stateKey = "program13";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram14: {
        stateKey = "program14";
        defaultStateValue = "empty";
        break;
    }
    case stateProgram15: {
        stateKey = "program15";
        defaultStateValue = "empty";
        break;
    }
    case stateProgramNumber: {
        stateKey = "programNumber";
        defaultStateValue = "empty";
        break;
    }
    case stateCurrentSlice: {
        stateKey = "currentSlice";
        defaultStateValue = "empty";
        break;
    }
    case stateSliceButton: {
        stateKey = "sliceButton";
        defaultStateValue = "empty";
        break;
    }
    case stateSigSampleLoaded: {
        stateKey = "sig_SampleLoaded";
        defaultStateValue = "empty";
        break;
    }
    case stateSigProgramLoaded: {
        stateKey = "sig_ProgramLoaded";
        defaultStateValue = "empty";
        break;
    }
    case stateSigCurrentSlice: {
        stateKey = "sig_CurrentSlice";
        defaultStateValue = "-1";
        break;
    }
    case stateSampleFile: {
        stateKey = "sampleFile";
        state.hints = kStateIsOnlyForDSP;
        break;
    }
    case stateSampleRate: {
        stateKey = "sampleRate";
        state.hints = kStateIsOnlyForDSP;
        break;
    }

    } // switch
} // initState

String NinjasPlugin::getState ( const char* key ) const
{
    if ( std::strcmp ( key, "filepathFromState" ) == 0 ) {
        return String ( filepath.c_str() );
    }

    if ( std::strcmp ( key, "filepathFromUI" ) == 0 ) {
             return String ( filepath.c_str() );
        }
    if ( std::strcmp ( key, "programNumber" ) == 0 ) {
        return String ( programNumber.load() );
    }
    if ( std::strcmp ( key, "currentSlice" ) == 0 ) {
        return String ( Programs[programNumber].currentSlice );
    }
    if ( std::strcmp ( key, "program00" ) == 0 ) {
        return String ( serializeProgram ( 0 ).c_str() );
    }
    if ( std::strcmp ( key, "program01" ) == 0 ) {
        return String ( serializeProgram ( 1 ).c_str() );
    }
    if ( std::strcmp ( key, "program02" ) == 0 ) {
        return String ( serializeProgram ( 2 ).c_str() );
    }
    if ( std::strcmp ( key, "program03" ) == 0 ) {
        return String ( serializeProgram ( 3 ).c_str() );
    }
    if ( std::strcmp ( key, "program04" ) == 0 ) {
        return String ( serializeProgram ( 4 ).c_str() );
    }
    if ( std::strcmp ( key, "program05" ) == 0 ) {
        return String ( serializeProgram ( 5 ).c_str() );
    }
    if ( std::strcmp ( key, "program06" ) == 0 ) {
        return String ( serializeProgram ( 6 ).c_str() );
    }
    if ( std::strcmp ( key, "program07" ) == 0 ) {
        return String ( serializeProgram ( 7 ).c_str() );
    }
    if ( std::strcmp ( key, "program08" ) == 0 ) {
        return String ( serializeProgram ( 8 ).c_str() );
    }
    if ( std::strcmp ( key, "program09" ) == 0 ) {
        return String ( serializeProgram ( 9 ).c_str() );
    }
    if ( std::strcmp ( key, "program10" ) == 0 ) {
        return String ( serializeProgram ( 10 ).c_str() );
    }
    if ( std::strcmp ( key, "program11" ) == 0 ) {
        return String ( serializeProgram ( 11 ).c_str() );
    }
    if ( std::strcmp ( key, "program12" ) == 0 ) {
        return String ( serializeProgram ( 12 ).c_str() );
    }
    if ( std::strcmp ( key, "program13" ) == 0 ) {
        return String ( serializeProgram ( 13 ).c_str() );
    }
    if ( std::strcmp ( key, "program14" ) == 0 ) {
        return String ( serializeProgram ( 14 ).c_str() );
    }
    if ( std::strcmp ( key, "program15" ) == 0 ) {
        return String ( serializeProgram ( 15 ).c_str() );
    }

    if ( std::strcmp ( key, "sig_SampleLoaded" ) == 0 ) {
        return String ( ! bypass.load() ); // if not bypassed sample is loaded. UI should reload sample when state restored
    }
    if ( std::strcmp ( key, "sampleFile" ) == 0 ) {
        return bypass && keptLongest == 0 ? String() : String::asBase64 ( sampleFile.data(), sampleFile.size() );
    }
    if ( std::strcmp ( key, "sampleRate" ) == 0 ) {
        return bypass && keptLongest == 0 ? String() : String ( sliceRate );
    }
    return String ( "empty" );
}

void NinjasPlugin::setState ( const char* key, const char* value )
{
    
    if ( strcmp ( value, "empty" ) == 0 ) {
        return;
    }

    if ( strcmp ( key, "sliceButton" ) == 0 ) {
        if ( strcmp ( value, "true" ) == 0 && ! bypass ) {
            program sliced = Programs[programNumber];
            std::fill_n ( sliced.a_slices, 128, Slice() );
            std::fill_n ( sliced.Attack, 128, 0.001f );
            std::fill_n ( sliced.Decay,128, 0.001f );
            std::fill_n ( sliced.Sustain, 128, 1.0f );
            std::fill_n ( sliced.Release, 128, 0.001f );
            if ( slicemode == RAW )
                createSlicesRaw ( sliced );
            else
                createSlicesOnsets ( sliced );
            {
                const Exclusive exclusive ( inUse );
                Programs[programNumber] = sliced;
            }
            ++programsLoaded;
            sig_LoadProgram = true;
        }
    }

    if ( strcmp ( key, "filepathFromState" ) == 0 ) {
        unloadSample(); // "sampleFile" comes after it, except from the original
        filepath = value;
        std::vector<uint8_t> contents;
        if ( readFile ( filepath, contents ) )
            loadSample ( filepath, contents, false );
    }

    if ( strcmp ( key, "sampleFile" ) == 0 && *value != 0 ) {
        std::vector<uint8_t> contents;
        if ( std::strlen ( value ) / 4 * 3 <= maxFileSize + 3 )
            contents = d_getChunkFromBase64String ( value );
        if ( sliceRate == samplerate && ! contents.empty() && contents == sampleFile ) {
            bypass = false; // the same as before
            sig_SampleLoaded = true;
            ++samplesLoaded;
        } else if ( ! loadSample ( filepath, contents, false ) && longestSample > 0 ) {
            keepSample ( filepath, contents );
        }
    }

    if ( strcmp ( key, "sampleRate" ) == 0 && *value != 0 ) {
        const double rate = std::atof ( value );
        if ( rate >= 1000 && rate <= 1000000 ) {
            sliceRate = rate;
            if ( active )
                scaleSlices(); // otherwise the host may still set another rate
        }
    }

    if ( strcmp ( key, "filepathFromUI" ) == 0 ) {
        std::vector<uint8_t> contents;
        if ( readFile ( value, contents ) )
            loadSample ( value, contents, true );
    }

    if ( strcmp ( key, "slices" ) == 0 ) {
        const char* p = value;
        char * end;
        program edited = Programs[programNumber];
        for ( int index = 0; index < 256; ++index, p = end ) {
            const long position = std::max ( 0L, std::min ( maxPosition, std::strtol ( p, &end, 10 ) ) );
            if ( p == end )
                break;
            Slice& slice = edited.a_slices[index / 2];
            ( index % 2 == 0 ? slice.sliceStart : slice.sliceEnd ) = std::min<long> ( maxPosition, position * sampleChannels );
        }
        const Exclusive exclusive ( inUse );
        std::copy_n ( edited.a_slices, 128, Programs[programNumber].a_slices );
    }

    if ( strcmp ( key, "storeprogram" ) == 0 ) {
        char* end;
        const long oldProgram = std::strtol ( value, &end, 10 ), newProgram = std::strtol ( end, nullptr, 10 );
        if ( oldProgram >= 0 && oldProgram < 16 && newProgram >= 0 && newProgram < 16 )
            setProgram ( oldProgram, newProgram );
    }

    if ( strcmp ( key, "program00" ) == 0 ) {
        deserializeProgram ( 0,value );
    }
    if ( strcmp ( key, "program01" ) == 0 ) {
        deserializeProgram ( 1,value );
    }
    if ( strcmp ( key, "program02" ) == 0 ) {
        deserializeProgram ( 2,value );
    }
    if ( strcmp ( key, "program03" ) == 0 ) {
        deserializeProgram ( 3,value );
    }
    if ( strcmp ( key, "program04" ) == 0 ) {
        deserializeProgram ( 4,value );
    }
    if ( strcmp ( key, "program05" ) == 0 ) {
        deserializeProgram ( 5,value );
    }
    if ( strcmp ( key, "program06" ) == 0 ) {
        deserializeProgram ( 6,value );
    }
    if ( strcmp ( key, "program07" ) == 0 ) {
        deserializeProgram ( 7,value );
    }
    if ( strcmp ( key, "program08" ) == 0 ) {
        deserializeProgram ( 8,value );
    }
    if ( strcmp ( key, "program09" ) == 0 ) {
        deserializeProgram ( 9,value );
    }
    if ( strcmp ( key, "program10" ) == 0 ) {
        deserializeProgram ( 10,value );
    }
    if ( strcmp ( key, "program11" ) == 0 ) {
        deserializeProgram ( 11,value );
    }
    if ( strcmp ( key, "program12" ) == 0 ) {
        deserializeProgram ( 12,value );
    }
    if ( strcmp ( key, "program13" ) == 0 ) {
        deserializeProgram ( 13,value );
    }
    if ( strcmp ( key, "program14" ) == 0 ) {
        deserializeProgram ( 14,value );
    }
    if ( strcmp ( key, "program15" ) == 0 ) {
        deserializeProgram ( 15,value );
    }

    if ( strcmp ( key,  "programNumber" ) == 0 ) {
        programNumber = toNumber ( value, 0, 15 );
    }

    if ( strcmp ( key, "currentSlice" ) == 0 ) {
        Programs[programNumber].currentSlice = toNumber ( value, 0, 127 );
     }

    if ( strcmp ( key, "sig_SampleLoaded" ) == 0 ) {
        sig_SampleLoaded = false;
    }

    if ( strcmp ( key, "sig_LoadProgram" ) == 0 ) {
        sig_LoadProgram = false;
    }

    if ( strcmp ( key, "sig_CurrentSlice" ) == 0 ) {
        sig_currentSlice = -1;
    }

}
/* --------------------------------------------------------------------------------------------------------
* Internal data
*/

/**
Get the current value of a parameter.
The host may call this function from any context, including realtime processing.
*/
float NinjasPlugin::getParameterValue ( uint32_t index ) const

{
    float return_Value = 0.0f;
    int voice = ( Programs[programNumber].currentSlice + 60 ) %128;

    switch ( index ) {
    case paramProgramNumber: {
        return_Value = ( float ) programNumber;
        break;
    }
    case paramSigSampleLoaded: {
        return_Value = ( float ) sig_SampleLoaded;
        break;
    }
    case paramSigLoadProgram: {
        return_Value = ( float ) sig_LoadProgram;
        break;
    }

    case paramCurrentSlice: {
        return_Value = sig_currentSlice;
        break;
    }

    case paramNumberOfSlices:
        return_Value = ( float ) Programs[programNumber].slices;
        break;
    case paramAttack:
        return_Value = Programs[programNumber].Attack[voice];
        break;
    case paramDecay:
        return_Value = Programs[programNumber].Decay[voice];
        break;
    case paramSustain:
        return_Value = Programs[programNumber].Sustain[voice];
        break;
    case paramRelease:
        return_Value = Programs[programNumber].Release[voice];
        break;
    case paramSliceMode:
        return_Value = slicemode;
        break;
    case paramSliceSensitivity:
        return_Value = sliceSensitivity;
        break;
    case paramProgramGrid:
        return_Value = programGrid;
        break;
    case paramPlayMode:
        return_Value = Programs[programNumber].a_slices[Programs[programNumber].currentSlice].playmode;
        break;
    case paramPitchbendDepth:
        return_Value = pitchbendDepth/2;
    }
    return return_Value;

}

/**
Change a parameter value.
The host may call this function from any context, including realtime processing.
When a parameter is marked as automable, you must ensure no non-realtime operations are performed.
@note This function will only be called for parameter inputs.
*/
void NinjasPlugin::setParameterValue ( uint32_t index, float value )
{
    int voice = ( Programs[programNumber].currentSlice + 60 ) % 128;
    switch ( index ) {
    case paramNumberOfSlices:
        Programs[programNumber].slices = ( int ) value;
        break;
    case paramAttack:
        Programs[programNumber].Attack[voice] = value;
        break;
    case paramDecay:
        Programs[programNumber].Decay[voice] = value;
        break;
    case paramSustain:
        Programs[programNumber].Sustain[voice] = value;
        break;
    case paramRelease:
        Programs[programNumber].Release[voice] = value;
        break;
    case paramSliceMode:
        slicemode = ( SLICEMODE ) value;
        break;
    case paramSliceSensitivity:
        sliceSensitivity = value;
        ++onsetsWanted; // found on the main thread
        break;
    case paramProgramGrid:
        programGrid = value;
        break;
    case paramProgramNumber: {
        programNumber = value;
        break;
    }
    case paramPlayMode: {
        Programs[programNumber].a_slices[Programs[programNumber].currentSlice].playmode = static_cast<slicePlayMode> ( value );
        break;
    }
    case paramPitchbendDepth: {
        pitchbendDepth = ( int ) value * 2;
        pitchbendStep  = 16384.0f / pitchbendDepth;
        break;
    }
    case paramOneShotForward: {
        if ( value < 0.5f ) // a button: 0 is its rest, also in a state
            break;
        Programs[programNumber].a_slices[Programs[programNumber].currentSlice].playmode = ONE_SHOT_FWD;
        break;
    }
    case paramOneShotReverse: {
        if ( value < 0.5f ) // a button: 0 is its rest, also in a state
            break;
        Programs[programNumber].a_slices[Programs[programNumber].currentSlice].playmode = ONE_SHOT_REV;
        break;
    }
    case paramLoopForward: {
        if ( value < 0.5f ) // a button: 0 is its rest, also in a state
            break;
        Programs[programNumber].a_slices[Programs[programNumber].currentSlice].playmode = LOOP_FWD;
        break;
    }
    case paramLoopReverse: {
        if ( value < 0.5f ) // a button: 0 is its rest, also in a state
            break;
        Programs[programNumber].a_slices[Programs[programNumber].currentSlice].playmode = LOOP_REV;
        break;
    }
    case paramLoadSample : 
        break;
    default:
        break;
    }
} // setParameterValue

/* --------------------------------------------------------------------------------------------------------
* Audio/MIDI Processing */

//------------------- inputs unused   , outputs        , size of block we process, pointer to midi data       , number of midi events in current block
void NinjasPlugin::run ( const float**, float** outputs, uint32_t frames,          const MidiEvent* midiEvents, uint32_t midiEventCount )
{
    float* const outL = outputs[0]; // output ports , stereo
    float* const outR = outputs[1];
    uint32_t framesDone = 0;
    uint32_t curEventIndex = 0; // index for midi event to process

    // The main thread has the flag only while it copies a finished program or sample
    bool isMine = false;
    for ( int i = 0; i < 2000 && ! isMine; i++ )
        isMine = ! inUse.test_and_set ( std::memory_order_acquire );
    if ( ! isMine ) {
        std::fill_n ( outL, frames, 0.0f );
        std::fill_n ( outR, frames, 0.0f );
        lostEvents = lostEvents || midiEventCount > 0;
        return;
    }
    if ( lostEvents ) {
        for ( Voice& voice : voices )
            voice.adsr.adsr_stage = RELEASE;
        lostEvents = false;
    }

    while ( framesDone < frames ) { // we have frames to process !!
        if ( !bypass ) {
            // process any ready midi events
            // we have midi data to proces, at precisly the current audio frame in the loop
            while ( curEventIndex < midiEventCount && framesDone == midiEvents[curEventIndex].frame ) { // the .frame is the offset of the midi event in current block
                if ( midiEvents[curEventIndex].size > MidiEvent::kDataSize ) // not excatly shure what's happening here. this is in both Nekobi and Kars sourcecode
                    continue;

                int status = midiEvents[curEventIndex].data[0]; // midi status
                // int channel = status & 0x0F ; // get midi channel
                int message = status & 0xF0 ; // get midi message
                int data1 = midiEvents[curEventIndex].data[1] & 0x7f; // note number
                int data2 = midiEvents[curEventIndex].data[2]; //

                switch ( message ) {
                case 0x80 : { // note off
                    int index = data1;
                    bool voice_playing = voices[index].active;
                    if ( voice_playing == false ) {
                        break; // note wasn't playing anyway .. ignore
                    }
                    if ( voice_playing )
                        voices[index].adsr.adsr_stage = stage_of_ADSR::RELEASE;
                    break;
                }

                case 0x90 : { // note on
                    // if velocity == 0 it's actually a note off event
                    if (data2 == 0)
                    {
                        voices[data1].adsr.adsr_stage = stage_of_ADSR::RELEASE;
                        break;
                    }
                    //c4 is 60
                    int index = ( data1 + 68 ) % 128;
                    if ( index < 0 || index > Programs[programNumber].slices -1 ) {
                        break;
                    }
                    // new note .. let's activate
                    voices[data1].active = true;
                    voices[data1].notenumber = index;
                    voices[data1].velocity = data2;
                    voices[data1].gain = ( float ) data2 / 127.0f;

                    // init adsr
                    voices[data1].adsr.adsr_stage = ATTACK;
                    voices[data1].adsr.adsr_gain = 0.0f;

                    // set adsr values
                    voices[data1].adsr.attack  = Programs[programNumber].Attack[data1];
                    voices[data1].adsr.decay   = Programs[programNumber].Decay[data1];
                    voices[data1].adsr.sustain = Programs[programNumber].Sustain[data1];
                    voices[data1].adsr.release = Programs[programNumber].Release[data1];

                    // calculate gain
                    voices[data1].adsr.attack_gain  = ( 1.0f / voices[data1].adsr.attack )  / samplerate;
                    voices[data1].adsr.decay_gain   = - ( 1.0f / voices[data1].adsr.decay )  / samplerate;
                    voices[data1].adsr.release_gain = - ( 1.0f / voices[data1].adsr.release )  / samplerate;

                    // check playmode
                    // if LOOP_REV or ONE_SHOT_REV set playback indici to end of slice
                    if ( Programs[programNumber].a_slices[index].playmode == LOOP_REV || Programs[programNumber].a_slices[index].playmode == ONE_SHOT_REV ) {
                        voices[data1].playbackIndex = Programs[programNumber].a_slices[index].sliceEnd - Programs[programNumber].a_slices[index].sliceStart;
                        voices[data1].framePosition = ( int ) ( Programs[programNumber].a_slices[index].sliceEnd - Programs[programNumber].a_slices[index].sliceStart ) / sampleChannels;

                    }

                    else {   // playmode is forward .. playback indici to start
                        voices[data1].playbackIndex = 0;
                        voices[data1].framePosition = 0;
                    }

                    // set sig_currentSlice
                    sig_currentSlice = index;
                    Programs[programNumber].currentSlice = index;
                    ++notesPlayed;

                    float transpose = ( pitchbend / pitchbendStep ) - ( pitchbendDepth/2 );
                    voices[data1].frameDelta=pow ( 2.0, transpose / 12.0 );
                    break;

                } // case 0x90

                case 0xb0: { // all sound off, all notes off
                    if ( data1 == 120 || data1 == 123 )
                        for ( Voice& voice : voices )
                            voice.adsr.adsr_stage = RELEASE;
                    break;
                }

                case 0xe0: { // pitchbend
                    pitchbend = ( data2 * 128 ) + data1;
                    break;
                }

                case 0xc0: { // program change
                    programNumber = data1 % 16;
                    break;
                }

                } // switch

                curEventIndex++; // we've processed a midi event,increase index so we know which midi event to process next
            }
            // loop through active voices
            int voice_count {0};
            for ( int i = 0 ; i < 128 ; i++ ) {
                if ( voices[i].active ) {
                    voice_count++;
                    // get the raw samples from the voice
                    // float* pointer will allow any amount of samples to be pulled in
                    //
                    int slice = ( i+68 ) %128;
                    int sliceStart = Programs[programNumber].a_slices[slice].sliceStart; //fix this !
                    int sliceEnd = Programs[programNumber].a_slices[slice].sliceEnd;
                    int pos = voices[i].playbackIndex;
                    const int last = ( int ) sampleVector.size() - sampleChannels;
                    if ( sliceStart + pos > last || sliceStart + pos < 0 ) {
                        pos = 0;
                    }

                    // a state can have slices that aren't in the sample
                    float* sample = &sampleVector[std::max ( 0, std::min ( last, sliceStart+pos ) )];
                    float sampleL { *sample };
                    float sampleR { * ( sample + ( sampleChannels -1 ) ) };
                    // process adsr to get the gain back
                    switch ( voices[i].adsr.adsr_stage ) {
                    case ATTACK: {
                        if ( voices[i].adsr.adsr_gain < 1.0f )
                            voices[i].adsr.adsr_gain += voices[i].adsr.attack_gain;
                        else {
                            voices[i].adsr.adsr_gain = 1.0f;
                            voices[i].adsr.adsr_stage = DECAY;
                        }
                        break;
                    }
                    // now go into decayg
                    case DECAY: {
                        if ( voices[i].adsr.adsr_gain > voices[i].adsr.sustain )
                            voices[i].adsr.adsr_gain += voices[i].adsr.decay_gain;
                        else {
                            voices[i].adsr.adsr_gain = voices[i].adsr.sustain;
                            voices[i].adsr.adsr_stage = SUSTAIN;
                        }
                        break;
                    }
                    // sustain
                    case SUSTAIN: {
                        //	return adsr_gain;
                        break;
                    }
                    // release phase ; should be triggered by note off
                    case RELEASE: {
                        if ( voices[i].adsr.adsr_gain > 0.0f )
                            voices[i].adsr.adsr_gain += voices[i].adsr.release_gain;
                        else {
                            // gain might have dipped below 0.0
                            voices[i].adsr.adsr_gain = 0.0f;
                            voices[i].active = false;
                        }
                        break;
                    }

                    }

                    gain = voices[i].gain * voices[i].adsr.adsr_gain;

                    sampleL = sampleL * gain;
                    sampleR = sampleR * gain;

                    // put samples in mixer

                    mixer.leftChannel  += sampleL;
                    mixer.rightChannel += sampleR;
                    mixer.samples++;

                    // increase sample reading position
                    float transpose = ( pitchbend/pitchbendStep ) - ( pitchbendDepth/2 );
                    voices[i].frameDelta=pow ( 2.0, transpose / 12.0 );
                    float frameDelta = voices[i].frameDelta;

                    // set frameDelta to negative if direction is reverse

                    if ( Programs[programNumber].a_slices[slice].playmode == LOOP_REV || Programs[programNumber].a_slices[slice].playmode == ONE_SHOT_REV )
                        frameDelta=-frameDelta;

                    // add the frameDelta, when it's negative this should substract

                    voices[i].framePosition += frameDelta;
                    int tmp = ( int ) voices[i].framePosition;
                    tmp = tmp * sampleChannels;

                    // check bounderies according to playmode: loop or oneshot.
                    switch ( Programs[programNumber].a_slices[slice].playmode ) {
                    case LOOP_FWD: {
                        if ( sliceStart + tmp >= ( sliceEnd-sampleChannels ) ) {
                            voices[i].playbackIndex = 0;
                            voices[i].framePosition = 0;
                        } else {
                            voices[i].playbackIndex = tmp;
                        }
                        break;
                    }

                    case LOOP_REV: {
                        if ( sliceStart + tmp <= sliceStart ) {
                            voices[i].playbackIndex = sliceEnd - sliceStart;
                            voices[i].framePosition = ( sliceEnd -sliceStart ) / sampleChannels;
                        } else
                            voices[i].playbackIndex = tmp;
                        break;
                    }
                    case ONE_SHOT_FWD: {
                        if ( sliceStart + tmp >= ( sliceEnd-sampleChannels ) ) {
                            voices[i].active=false;
                        } else voices[i].playbackIndex = tmp;
                        break;
                    }
                    case ONE_SHOT_REV: {
                        if ( sliceStart + tmp <= sliceStart ) {
                            voices[i].active=false;
                        } else
                            voices[i].playbackIndex = tmp;
                        break;
                    }

                    } //switch
                }// if voices[i].active
            } // end for loop through active voices

            if ( voice_count == 0 ) {
                mixer.leftChannel += 0;
                mixer.rightChannel += 0;
                ++mixer.samples;
            }
            // more than +40 dBFS is a fault in the sample
            const float limit = 99.99999f;
            float left = std::max ( -limit, std::min ( limit, mixer.leftChannel /   sqrtf ( ( float ) mixer.samples ) ) );
            float right = std::max ( -limit, std::min ( limit, mixer.rightChannel / sqrtf ( ( float ) mixer.samples ) ) );
            // reset mixer
            mixer.samples = 0;
            mixer.leftChannel = 0.0f;
            mixer.rightChannel = 0.0f;

            outL[framesDone] = left;
            outR[framesDone] = right;
        } else {
            // no voices playing
            outL[framesDone] = 0; // output 0 == silence
            outR[framesDone] = 0;
        }
        ++framesDone;

    }
    inUse.clear ( std::memory_order_release );
}// run()

// slice funtions

void NinjasPlugin::createSlicesRaw ( program& p )
{
    for ( int s = 0 ; s < 128 ; s++ ) {
        p.a_slices[s].sliceStart = 0;
        p.a_slices[s].sliceEnd = 0;
    }

    long double sliceSize = ( long double ) ( sampleSize * sampleChannels ) / ( long double ) p.slices;
    for ( int i = 0 ; i < p.slices; i++ ) {
        p.a_slices[i].sliceStart = ( int ) i * sliceSize;
        p.a_slices[i].sliceStart = p.a_slices[i].sliceStart;
        p.a_slices[i].sliceEnd   = ( ( int ) ( i+1 ) * sliceSize ) - 1;
        p.a_slices[i].sliceEnd = p.a_slices[i].sliceEnd;
    }
}

void NinjasPlugin::getOnsets ()
{
    const unsigned wanted = onsetsWanted;
    if ( wanted == onsetsDone || sampleSize == 0 )
        return;
    onsetsDone = wanted;
    // temp sample vector
    std::vector<float> tmp_sample_vector;
    int hop_size = 256;
    int win_s = 512;
    fvec_t ftable;               // 1. create fvec without allocating it
    uintptr_t readptr = 0;
    ftable.length = hop_size;    // 2. set ftable length
    fvec_t * out = new_fvec ( 2 ); // output position
    if ( sampleChannels == 2 ) { // create mono sample
        for ( int i=0, j=0 ; i < sampleSize; i++ ) {
            // sum to mono
            float sum_mono = ( sampleVector[j] + sampleVector[j+1] ) * 0.5f;
            tmp_sample_vector.push_back ( sum_mono );
            j+=2;
        }
    } else {
        tmp_sample_vector = sampleVector;
    }

    // create onset object
    aubio_onset_t  * onset = new_aubio_onset ( "specdiff", win_s, hop_size, samplerate );
    aubio_onset_set_threshold ( onset, 1 - sliceSensitivity ) ;
    onsets.clear();
    while ( readptr + hop_size <= tmp_sample_vector.size() ) {
        ftable.data = &tmp_sample_vector[readptr];
        aubio_onset_do ( onset, &ftable, out );
        if ( out->data[0] != 0 ) {
            onsets.push_back ( aubio_onset_get_last ( onset ) );
        }
        readptr += hop_size;
    }
    
    del_aubio_onset ( onset );
    del_fvec ( out );
}

void NinjasPlugin::createSlicesOnsets ( program& p )
{
    if ( sampleSize == 0 ) {
        return;
    }
    getOnsets(); // the sensitivity may be new
    if ( onsets.empty() ) {
        createSlicesRaw ( p );
        return;
    }
    long double sliceSize = ( long double ) sampleSize / ( long double ) p.slices;

    // raw slicing
    for ( int i = 0 ; i < p.slices; i++ ) {
        int64_t start = ( ( int ) i * sliceSize );
        int64_t end = ( ( ( int ) ( i+1 ) * sliceSize ) - 1 );
        // map to nearest onset
        int64_t onset_start = find_nearest ( onsets,start );
        int64_t onset_end = find_nearest ( onsets,end )-1;

        p.a_slices[i].sliceStart =  onset_start * sampleChannels ;
        p.a_slices[i].sliceEnd = onset_end * sampleChannels ;
        // set slice end of last slice to end of sample
        if ( i == p.slices -1 ) {
            p.a_slices[i].sliceEnd = end * sampleChannels ;
        }
    }
    // purge zero lenght slices

    int totalSlices = 0;
    Slice temp[128];
    for ( int i = 0; i < p.slices; i++ ) {
        // an end before the first onset is below 0, so not int64_t: positions have 32 bits in WebAssembly
        long start = p.a_slices[i].sliceStart;
        long end = p.a_slices[i].sliceEnd;
        int64_t length = end - start;
         if ( length > 0 ) {
            temp[totalSlices]=p.a_slices[i];
            totalSlices++;
        }
    }
    if ( totalSlices == 0 ) {
        p.slices = 1;
        createSlicesRaw ( p );
        return;
    }
    p.slices = totalSlices;
    for ( int i = 0 ; i < totalSlices; i++ ) {
        p.a_slices[i]=temp[i];
    }
    //FIXME paramNumberOfSlices isn't updated
}

int64_t NinjasPlugin::find_nearest ( std::vector<uint_t> & haystack, uint_t needle )
{
    auto distance_to_needle_comparator = [&] ( int64_t && a,  int64_t && b ) {
        return std::abs ( a - needle ) < std::abs ( b - needle );
    };

    return *std::min_element ( std::begin ( haystack ), std::end ( haystack ), distance_to_needle_comparator );
}

bool NinjasPlugin::readFile ( [[maybe_unused]] const std::string& path, [[maybe_unused]] std::vector<uint8_t>& contents )
{
#if DISTRHO_PLUGIN_WANT_DIRECT_ACCESS
    std::ifstream file ( path, std::ios::binary );
    contents.assign ( std::istreambuf_iterator<char> ( file ), {} );
    return ! contents.empty();
#else
    return false; // no files in a web page's plugin: the editor sends their contents
#endif
}

/** Before and after resampling. Asked before decoding, which would take a lot of memory. */
bool NinjasPlugin::isTooLong ( double frames, int channels, double rate )
{
    const double longest = maxSamples / channels / std::max ( rate, samplerate );
    if ( frames / rate <= longest )
        return false;
    longestSample = longest;
    return true;
}

bool NinjasPlugin::decodeSample ( const std::string& path, const std::vector<uint8_t>& contents, std::vector<float>& samples, int& channels, sf_count_t& frames )
{
    int file_samplerate ( 0 );
    longestSample = 0;
    if ( contents.empty() || contents.size() > maxFileSize )
        return false;

    // get extension
    std::string ext = path.substr ( path.find_last_of ( "." ) + 1 );
    std::transform ( ext.begin(), ext.end(), ext.begin(), ::tolower );

    if ( ext == "mp3" ) {
        struct Length { double frames; int channels, rate; } length = {};
        mp3dec_iterate_buf ( contents.data(), contents.size(), [] ( void* user, const uint8_t* frame, int, size_t, mp3dec_frame_info_t* info ) {
            static_cast<Length*> ( user )->frames += hdr_frame_samples ( frame );
            static_cast<Length*> ( user )->channels = info->channels;
            static_cast<Length*> ( user )->rate = info->hz;
            return 0;
        }, &length );
        if ( length.frames == 0 || isTooLong ( length.frames, length.channels, length.rate ) )
            return false;
        mp3dec_t mp3d;
        mp3dec_file_info_t info = {};
        mp3dec_load_buf ( &mp3d, contents.data(), contents.size(), &info, NULL, NULL );
        file_samplerate = info.hz;
        channels = info.channels;
        if ( info.buffer != nullptr && info.samples <= maxSamples )
            samples.assign ( info.buffer, info.buffer + info.samples );
        std::free ( info.buffer );
    } else {
        MemoryFile file { contents, 0 };
        SF_INFO info = {};
        SNDFILE* const handle = sf_open_virtual ( &memoryIo, SFM_READ, &info, &file );
        if ( handle == nullptr )
            return false;
        channels = info.channels;
        file_samplerate = info.samplerate;
        if ( channels < 1 || file_samplerate < 1 || ( info.frames < SF_COUNT_MAX && isTooLong ( info.frames, channels, file_samplerate ) ) ) {
            sf_close ( handle );
            return false;
        }
        // in pieces: a damaged file can claim any length
        std::vector<float> piece ( 16384 * channels );
        while ( samples.size() <= maxSamples ) {
            const sf_count_t count = sf_readf_float ( handle, piece.data(), 16384 );
            if ( count <= 0 )
                break;
            samples.insert ( samples.end(), piece.begin(), piece.begin() + count * channels );
        }
        sf_close ( handle );
    }

    if ( channels < 1 || file_samplerate < 1 || samples.size() < ( size_t ) channels )
        return false;
    frames = samples.size() / channels;
    if ( isTooLong ( frames, channels, file_samplerate ) )
        return false;
    samples.resize ( frames * channels );
    for ( float& sample : samples )
        sample = std::isfinite ( sample ) ? std::max ( -100.0f, std::min ( 100.0f, sample ) ) : 0.0f;

    // check if samplerate != host_samplerate
    if ( file_samplerate != samplerate ) {
        std::vector<float> resampled;
        SRC_DATA src_data = {};
        src_data.data_in = samples.data();
        src_data.input_frames = frames;
        src_data.src_ratio = samplerate / file_samplerate;
        const double wanted = frames * src_data.src_ratio;
        if ( wanted < 1 )
            return false;
        src_data.output_frames = wanted;
        resampled.resize ( src_data.output_frames * channels );
        src_data.data_out = resampled.data();
        if ( src_simple ( &src_data, SRC_SINC_BEST_QUALITY, channels ) != 0 || src_data.output_frames_gen < 1 )
            return false;
        frames = src_data.output_frames_gen;
        samples.swap ( resampled );
    }
    return true;
}

bool NinjasPlugin::loadSample ( const std::string& path, std::vector<uint8_t>& contents, bool fromUser )
{
    std::vector<float> samples;
    int channels = 1;
    sf_count_t frames = 0;
    if ( ! decodeSample ( path, contents, samples, channels, frames ) )
        return false; // what was there stays

    {
        const Exclusive exclusive ( inUse );
        std::fill_n ( voices, 128, Voice() );
        sampleVector.swap ( samples );
        sampleChannels = channels;
        sampleSize = frames;
        if ( fromUser )
            initPrograms();
    }
    sampleFile.swap ( contents );
    keptLongest = 0;
    filepath = path;
    sliceRate = samplerate;
    onsets.clear();
    ++onsetsWanted;
    getOnsets();
    if ( fromUser ) {
        // one slice, whatever the mode
        const Exclusive exclusive ( inUse );
        for ( program& p : Programs )
            createSlicesRaw ( p );
        for ( int i = 1; i < 16; i++ )
            Programs[i].a_slices[0].sliceEnd = sampleSize * sampleChannels;
        ++programsLoaded;
    }
    bypass = false;
    sig_SampleLoaded = true;
    ++samplesLoaded;
    return true;
}

void NinjasPlugin::unloadSample()
{
    // the data stays: often the same sample comes back
    bypass = true;
    {
        const Exclusive exclusive ( inUse );
        std::fill_n ( voices, 128, Voice() );
    }
    if ( keptLongest > 0 ) {
        sampleFile.clear(); // there are no samples of it
        keptLongest = 0;
    }
    sliceRate = samplerate;
    ++samplesLoaded;
    ++programsLoaded;
}

/** The sample doesn't fit at this sample rate: it is silent, but a session keeps it, with the slices as they are. */
void NinjasPlugin::keepSample ( const std::string& path, std::vector<uint8_t>& contents )
{
    unloadSample();
    keptLongest = longestSample;
    filepath = path;
    sampleFile.swap ( contents );
    std::vector<float> none;
    const Exclusive exclusive ( inUse );
    sampleVector.swap ( none );
    sampleSize = 0;
}

void NinjasPlugin::activate()
{
    active = true;
    scaleSlices();
}

void NinjasPlugin::deactivate()
{
    active = false;
}

void NinjasPlugin::sampleRateChanged ( double newSampleRate )
{
    samplerate = newSampleRate;
    if ( bypass && keptLongest == 0 ) {
        sampleFile.clear(); // its samples have the old rate
        sliceRate = samplerate;
        return;
    }
    const double oldRate = sliceRate;
    std::vector<uint8_t> contents = sampleFile;
    if ( loadSample ( filepath, contents, false ) )
        sliceRate = oldRate; // activate() converts them
    else if ( longestSample > 0 ) {
        keepSample ( filepath, contents );
        sliceRate = oldRate;
    } else
        unloadSample();
}

void NinjasPlugin::scaleSlices()
{
    if ( bypass || sliceRate == samplerate )
        return;
    const double ratio = samplerate / sliceRate;
    const auto scaled = [&] ( unsigned long position ) {
        const unsigned long channels = sampleChannels;
        return ( unsigned long ) std::min<double> ( maxPosition, std::round ( position / channels * ratio ) * channels + position % channels );
    };
    const Exclusive exclusive ( inUse );
    for ( program& p : Programs )
        for ( Slice& slice : p.a_slices ) {
            slice.sliceStart = scaled ( slice.sliceStart );
            slice.sliceEnd = scaled ( slice.sliceEnd );
        }
    sliceRate = samplerate;
    ++programsLoaded;
}

void NinjasPlugin::setProgram ( int oldProgram, int newProgram )
{
    const Exclusive exclusive ( inUse );
    Programs[newProgram]=Programs[oldProgram];
}
void NinjasPlugin::initPrograms()
{
    for ( int p=0; p < 16; p++ ) {
        Programs[p].program_isEmpty = true;
        Programs[p].slices = 1;
        Programs[p].currentSlice = 0;
        std::fill_n ( Programs[p].a_slices, 128, Slice() );
        std::fill_n ( Programs[p].Attack, 128, 0.001f );
        std::fill_n ( Programs[p].Decay,128, 0.001f );
        std::fill_n ( Programs[p].Sustain, 128, 1.0f );
        std::fill_n ( Programs[p].Release, 128, 0.001f );
        // std::fill_n ( Programs[p].OneShotFwd, 128, 1.0f );
        // std::fill_n ( Programs[p].OneShotRev,128, 0.0f );
        // std::fill_n ( Programs[p].LoopFwd, 128, 0.0f );
        // std::fill_n ( Programs[p].LoopRev, 128, 0.0f );
    }
    programNumber = 0;
}

std::string NinjasPlugin::serializeProgram ( int program ) const
{
    std::string programsString = "";
    programsString.append ( std::to_string ( Programs[program].slices ) );
    programsString.append ( " " );
    programsString.append ( std::to_string ( Programs[program].currentSlice ) );
    programsString.append ( " " );
    //  loop over slices
    for ( int i=0; i < 128 ; i++ ) {
        programsString.append ( std::to_string ( Programs[program].a_slices[i].sliceStart ) );
        programsString.append ( " " );
        programsString.append ( std::to_string ( Programs[program].a_slices[i].sliceEnd ) );
        programsString.append ( " " );
        programsString.append ( std::to_string ( Programs[program].a_slices[i].playmode ) );
        programsString.append ( " " );
        programsString.append ( std::to_string ( Programs[program].Attack[i] ) );
        programsString.append ( " " );
        programsString.append ( std::to_string ( Programs[program].Decay[i] ) );
        programsString.append ( " " );
        programsString.append ( std::to_string ( Programs[program].Sustain[i] ) );
        programsString.append ( " " );
        programsString.append ( std::to_string ( Programs[program].Release[i] ) );
        programsString.append ( " " );
    }
    return programsString;
}

void NinjasPlugin::deserializeProgram ( const int program_index, const char* string )
{
    if ( strcmp ( string, "empty" ) == 0 ) {
        //     std::cout << "programsString is empty" << std::endl;
        return;
    }
    const char *p = string;
    const auto number = [&p] ( long low, long high ) {
        char* end;
        const long value = std::strtol ( p, &end, 10 );
        p = end;
        return std::max ( low, std::min ( high, value ) );
    };
    const auto fraction = [&p] ( float low ) {
        char* end;
        const float value = std::strtof ( p, &end );
        p = end;
        return toRange ( value, low, 1.0f );
    };

    program loaded = Programs[program_index];
    loaded.slices = number ( 1, 128 );
    loaded.currentSlice = number ( 0, 127 );
    for ( int i=0; i < 128 ; i++ ) {
        loaded.a_slices[i].sliceStart = number ( 0, maxPosition );
        loaded.a_slices[i].sliceEnd = number ( 0, maxPosition );
        loaded.a_slices[i].playmode = static_cast<slicePlayMode> ( number ( 0, 3 ) );
        // ADSR
        loaded.Attack[i] = fraction ( 0.001f );
        loaded.Decay[i] = fraction ( 0.001f );
        loaded.Sustain[i] = fraction ( 0.0f );
        loaded.Release[i] = fraction ( 0.001f );
    }
    if ( *string == 0 )
        return;
    const Exclusive exclusive ( inUse );
    Programs[program_index] = loaded;
    ++programsLoaded;
}
/* ------------------------------------------------------------------------------------------------------------
* Plugin entry point, called by DPF to create a new plugin instance. */

Plugin* createPlugin()
{
    return new NinjasPlugin();
}

// -----------------------------------------------------------------------------------------------------------

END_NAMESPACE_DISTRHO


