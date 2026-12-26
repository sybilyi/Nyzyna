"""Applies the fixes that JUCE 9.0.7 lacks. Safe to run repeatedly.

Usage: python scripts/patch_juce.py third_party/JUCE
"""
import pathlib
import sys

FIXES = [
    # Windows starves painting while the mouse drags a knob; upstream fix d2097d0dd5 does the same on the display's clock.
    ("modules/juce_gui_basics/native/juce_Windowing_windows.cpp",
     """            return;

        if (renderContext != nullptr)
            renderContext->onVBlank();
""",
     """            return;

        if (GetUpdateRect (hwnd, nullptr, FALSE)) // NYZYNA
            handlePaintMessage();

        if (renderContext != nullptr)
            renderContext->onVBlank();
"""),
    # Device errors never reached the program; upstream fix e2414af5b1.
    ("modules/juce_audio_devices/audio_io/juce_AudioDeviceManager.cpp",
     """        inner.audioDeviceAboutToStart (device);
    }

    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                           [[maybe_unused]] int numInputChannels,
""",
     """        inner.audioDeviceAboutToStart (device);
    }

    void audioDeviceError (const String& errorMessage) override { inner.audioDeviceError (errorMessage); } // NYZYNA

    void audioDeviceIOCallbackWithContext (const float* const* inputChannelData,
                                           [[maybe_unused]] int numInputChannels,
"""),
    # Changing the driver type opened the default devices of the new type first, for ASIO every installed driver.
    ("modules/juce_audio_devices/audio_io/juce_AudioDeviceManager.cpp",
     """            AudioDeviceSetup s (*lastDeviceTypeConfigs.getUnchecked (i));
            insertDefaultDeviceNames (s);

            setAudioDeviceSetup (s, treatAsChosenDevice);
""",
     """            ignoreUnused (treatAsChosenDevice); // NYZYNA: AudioHost names the device itself
"""),
    # An unplugged interface was replaced by the default speakers and microphone: feedback, and nobody was told.
    ("modules/juce_audio_devices/audio_io/juce_AudioDeviceManager.cpp",
     """            closeAudioDevice();

            if (auto e = createStateXml())
                initialiseFromXML (*e, true, preferredDeviceName, &currentSetup);
            else
                initialiseDefault (preferredDeviceName, &currentSetup);
""",
     """            closeAudioDevice(); // NYZYNA: AudioHost tells the user
"""),
]


def main(root):
    for name, old, new in FIXES:
        path = pathlib.Path(root) / name
        text = path.read_bytes().decode("utf-8")
        eol = "\r\n" if "\r\n" in text else "\n"
        old, new = old.replace("\n", eol), new.replace("\n", eol)
        if new in text:
            continue
        if text.count(old) != 1:
            sys.exit("patch_juce: %s does not look like JUCE 9.0.7" % name)
        path.write_bytes(text.replace(old, new).encode("utf-8"))
        print("patched", name)


main(sys.argv[1])
