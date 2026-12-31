// The module's side of link.h: takes files from the page and shows it the sample, the programs and the voices.
#include "../plugins/Ninjas2/Ninjas2Plugin.hpp"
#include "link.h"

#include "plugin.h"

#include <cmath>
#include <cstring>

START_NAMESPACE_DISTRHO

class NinjasPage : public wclap_dpf::PageExtension
{
public:
    explicit NinjasPage (NinjasPlugin& p) : plugin (p) {}

    void opened (const Send& send) override
    {
        forgetSent();
        file.clear();
        fileSize = 0;
        updateNow (send);
    }

    void stateLoaded (const Send& send) override
    {
        forgetSent();
        updateNow (send);
    }

    void receive (uint8_t type, const uint8_t* data, size_t size, const Send& send) override
    {
        if (type == ninjas_link::fileBegin && size > 4)
        {
            std::memcpy (&fileSize, data, 4);
            fileName.assign (reinterpret_cast<const char*> (data) + 4, size - 4);
            file.clear();
            if (fileSize == 0 || fileSize > ninjas_link::maxFileSize)
                fileSize = 0;
            file.reserve (fileSize);
        }
        else if (type == ninjas_link::fileData && file.size() + size <= fileSize)
        {
            file.insert (file.end(), data, data + size);
            if (file.size() < fileSize)
                return;
            if (! plugin.loadSample (fileName, file, true))
            {
                const auto text = whyNot() + fileName;
                send (ninjas_link::message, text.data(), text.size());
            }
            else
            {
                stateChanged();
            }
            file = {};
            fileSize = 0;
            updateNow (send);
        }
        else if (plugin.keptLongest > 0 && (type == ninjas_link::slice || type == ninjas_link::sliceCount))
        {
            updateNow (send); // the slices wait with the sample
        }
        else if (type == ninjas_link::slice && size == sizeof (ninjas_link::SliceRequest))
        {
            // The number of slices and the mode are parameters too, but as such they take the way through the audio thread
            ninjas_link::SliceRequest request;
            std::memcpy (&request, data, size);
            plugin.Programs[plugin.programNumber].slices = std::clamp (request.slices, 1, 128);
            plugin.slicemode = static_cast<NinjasPlugin::SLICEMODE> (std::clamp (request.slicemode, 0, 1));
            plugin.setState ("sliceButton", "true");
            stateChanged();
            updateNow (send);
        }
        else if (type == ninjas_link::sliceCount && size == sizeof (int32_t))
        {
            int32_t count;
            std::memcpy (&count, data, size);
            plugin.Programs[plugin.programNumber].slices = std::clamp (count, 1, 128);
            stateChanged();
        }
    }

    void update (const Send& send) override
    {
        findOnsets();

        if (sentSample != plugin.samplesLoaded)
            beginSample (send);
        if (sendingSample)
        {
            sendSample (send);
            if (sendingSample)
                return; // the rest belongs to the new sample
        }

        sendPrograms (send);
        const ninjas_link::Status status { plugin.programNumber, sentLoaded != plugin.programsLoaded };
        if (status.reload || status.programNumber != sentNumber)
        {
            send (ninjas_link::status, &status, sizeof (status));
            sentNumber = status.programNumber;
            sentLoaded = plugin.programsLoaded;
            plugin.sig_LoadProgram = false;
        }
        if (sentOnsets != plugin.onsetsDone)
        {
            const std::vector<uint32_t> onsets (plugin.onsets.begin(), plugin.onsets.end());
            send (ninjas_link::onsets, onsets.data(), onsets.size() * 4);
            sentOnsets = plugin.onsetsDone;
        }
        if (const unsigned played = plugin.notesPlayed; played != sentNotes)
        {
            sentNotes = played;
            const int32_t slice = plugin.sig_currentSlice.exchange (-1);
            if (slice >= 0)
                send (ninjas_link::note, &slice, sizeof (slice));
        }
        sendVoices (send);
    }

private:
    /** The host gets the number of slices as the plugin has it now, and hears that there is something to save. */
    void stateChanged()
    {
        plugin.requestParameterValueChange (paramNumberOfSlices, (float) plugin.Programs[plugin.programNumber].slices);
        plugin.updateStateValue ("slices", "");
    }

    std::string whyNot() const
    {
        if (plugin.longestSample == 0)
            return "Can't load ";
        const auto seconds = (int) plugin.longestSample;
        return "Longer than " + std::to_string (seconds / 60) + (seconds % 60 < 10 ? ":0" : ":") + std::to_string (seconds % 60) + " min: ";
    }

    void forgetSent()
    {
        sentSample = plugin.samplesLoaded - 1;
        sentLoaded = plugin.programsLoaded - 1;
        sentOnsets = plugin.onsetsDone - 1;
        sentNotes = plugin.notesPlayed;
        sentPrograms = false;
        sentVoices = true;
        sendingSample = false;
    }

    /** Doesn't wait for the host's next call: it may have stopped the audio, and the calls with it. */
    void updateNow (const Send& send)
    {
        do
            update (send);
        while (sendingSample);
    }

    /** Takes a while with a long sample: only when the knob rests. */
    void findOnsets()
    {
        const unsigned wanted = plugin.onsetsWanted;
        onsetsRest = wanted == lastWanted ? onsetsRest + 1 : 0;
        lastWanted = wanted;
        if (onsetsRest >= 4 && ! plugin.bypass)
            plugin.getOnsets();
    }

    void beginSample (const Send& send)
    {
        sentSample = plugin.samplesLoaded;
        plugin.sig_SampleLoaded = false;
        sendPrograms (send);

        const auto channels = (size_t) plugin.sampleChannels;
        const auto& samples = plugin.sampleVector;
        waveform.clear();
        waveformSent = 0;
        if (! plugin.bypass)
        {
            float highest = 0.0f;
            for (const float sample : samples)
                highest = std::max (highest, std::fabs (sample));
            const float scale = (highest > 1.0f ? 1.0f / highest : 1.0f) * 157.0f; // half the display's height
            waveform.resize (plugin.sampleSize);
            for (size_t i = 0; i < waveform.size(); ++i)
                waveform[i] = (int16_t) ((channels == 2 ? (samples[i * 2] + samples[i * 2 + 1]) * 0.5f : samples[i * channels]) * scale);
        }

        const ninjas_link::SampleHeader header { (uint32_t) waveform.size(), (uint32_t) channels, (float) plugin.samplerate,
                                                 (uint32_t) plugin.keptLongest };
        std::vector<char> frame (sizeof (header) + plugin.filepath.size());
        std::memcpy (frame.data(), &header, sizeof (header));
        std::memcpy (frame.data() + sizeof (header), plugin.filepath.data(), plugin.filepath.size());
        send (ninjas_link::sampleBegin, frame.data(), frame.size());
        sendingSample = true;
    }

    void sendSample (const Send& send)
    {
        for (int i = 0; i < 4 && waveformSent < waveform.size(); ++i)
        {
            const auto count = std::min (waveform.size() - waveformSent, ninjas_link::pieceSize / 2);
            send (ninjas_link::sampleData, waveform.data() + waveformSent, count * 2);
            waveformSent += count;
        }
        if (waveformSent < waveform.size())
            return;
        sendingSample = false;
        waveform = {};
        sentLoaded = plugin.programsLoaded - 1; // shows them again
    }

    void sendPrograms (const Send& send)
    {
        struct { uint32_t index; ninjas_link::Program program; } frame;
        static_assert (sizeof (frame) == 4 + sizeof (ninjas_link::Program));
        for (frame.index = 0; frame.index < 16; ++frame.index)
        {
            const auto& from = plugin.Programs[frame.index];
            auto& to = frame.program;
            to.slices = from.slices;
            to.currentSlice = from.currentSlice;
            for (int i = 0; i < 128; ++i)
                to.a_slices[i] = { (uint32_t) from.a_slices[i].sliceStart, (uint32_t) from.a_slices[i].sliceEnd, from.a_slices[i].playmode };
            std::copy_n (from.Attack, 128, to.Attack);
            std::copy_n (from.Decay, 128, to.Decay);
            std::copy_n (from.Sustain, 128, to.Sustain);
            std::copy_n (from.Release, 128, to.Release);
            if (sentPrograms && std::memcmp (&programs[frame.index], &to, sizeof (to)) == 0)
                continue;
            programs[frame.index] = to;
            send (ninjas_link::program, &frame, sizeof (frame));
        }
        sentPrograms = true;
    }

    void sendVoices (const Send& send)
    {
        ninjas_link::Voice playing[128];
        size_t count = 0;
        for (int i = 0; i < 128; ++i)
            if (const auto& voice = plugin.voices[i]; voice.active && ! plugin.bypass)
                playing[count++] = { i, voice.notenumber, voice.playbackIndex, voice.adsr.adsr_gain };
        if (count > 0 || sentVoices)
            send (ninjas_link::voices, playing, count * sizeof (playing[0]));
        sentVoices = count > 0;
    }

    NinjasPlugin& plugin;
    std::vector<uint8_t> file;
    std::string fileName;
    uint32_t fileSize = 0;
    int onsetsRest = 0;
    unsigned lastWanted = 0;

    // what the page has
    std::vector<int16_t> waveform;
    size_t waveformSent = 0;
    bool sendingSample = false, sentPrograms = false, sentVoices = false;
    unsigned sentSample = 0, sentLoaded = 0, sentOnsets = 0, sentNotes = 0;
    int sentNumber = 0;
    ninjas_link::Program programs[16];
};

END_NAMESPACE_DISTRHO

std::unique_ptr<wclap_dpf::PageExtension> wclap_dpf::createPageExtension (DISTRHO_NAMESPACE::Plugin& plugin)
{
    return std::make_unique<DISTRHO_NAMESPACE::NinjasPage> (static_cast<DISTRHO_NAMESPACE::NinjasPlugin&> (plugin));
}
