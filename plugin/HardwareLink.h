// SPDX-License-Identifier: AGPL-3.0-or-later
// Evenkeel - Send to the SY77: what Evenkeel plays and edits goes out to a connected SY77 over MIDI.
// Short messages come from the audio thread through a lock-free queue, each stamped with the time it should go out
// (so the notes of a block keep their spacing); a sender thread puts them on the wire on time. SysEx dumps (a voice
// into the synth's edit buffer, its memory) come from the message thread and are paced so the synth can take them.
#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <array>
#include <atomic>
#include <deque>
#include <functional>
#include <mutex>
#include <vector>

class HardwareLink : private juce::Thread
{
public:
    HardwareLink() : juce::Thread ("Evenkeel to SY77") {}
    ~HardwareLink() override { close(); }

    // the MIDI output to the synth (its identifier from juce::MidiOutput::getAvailableDevices())
    bool open (const juce::String& identifier, juce::String& why)
    {
        close();
        auto out = juce::MidiOutput::openDevice (identifier);
        if (out == nullptr) { why = "Couldn't open that MIDI output (is it connected, or in use by another app?)."; return false; }
        {
            const std::lock_guard<std::mutex> l (outLock);
            port = std::move (out);
        }
        portName = port->getName();
        startThread (juce::Thread::Priority::highest);
        return true;
    }
    // (tests) messages go to a function instead of a MIDI port
    void openSink (std::function<void (const juce::MidiMessage&)> f)
    {
        close();
        {
            const std::lock_guard<std::mutex> l (outLock);
            sink = std::move (f);
        }
        portName = "test";
        startThread (juce::Thread::Priority::highest);
    }
    void close()
    {
        if (isThreadRunning())
        {
            for (int c = 0; c < 16; ++c) push (uint8_t (0xB0 | c), 123, 0, 3, 0);   // all notes off, on every channel
            for (int i = 0; i < 40 && pending() > 0; ++i) juce::Thread::sleep (5);
            signalThreadShouldExit();
            notify();
            stopThread (2000);
        }
        const std::lock_guard<std::mutex> l (outLock);
        port.reset();
        sink = nullptr;
        const std::lock_guard<std::mutex> q (sysexLock);
        sysex.clear();
    }
    bool isOpen() const { return port != nullptr || sink != nullptr; }
    juce::String name() const { return portName; }
    int sent() const { return sentCount.load(); }
    int sysexWaiting() const { const std::lock_guard<std::mutex> q (sysexLock); return (int) sysex.size(); }

    // (audio thread) a 1-3 byte message, to go out at `when` (Time::getMillisecondCounterHiRes); dropped when full
    void push (uint8_t b0, uint8_t b1, uint8_t b2, int len, double when) noexcept
    {
        int s1, n1, s2, n2;
        fifo.prepareToWrite (1, s1, n1, s2, n2);
        if (n1 + n2 == 0) return;
        buf[(size_t) (n1 > 0 ? s1 : s2)] = { when, { b0, b1, b2 }, (uint8_t) len };
        fifo.finishedWrite (1);
        notify();
    }
    // (message thread) one or more SysEx messages (F0 ... F7, back to back), each sent whole and paced
    void sendSysEx (const std::vector<uint8_t>& data)
    {
        size_t i = 0;
        const std::lock_guard<std::mutex> q (sysexLock);
        while (i < data.size())
        {
            if (data[i] != 0xF0) { ++i; continue; }
            size_t j = i + 1;
            while (j < data.size() && data[j] != 0xF7) ++j;
            if (j >= data.size()) break;
            sysex.emplace_back (data.begin() + (long) i, data.begin() + (long) j + 1);
            i = j + 1;
        }
        notify();
    }

private:
    struct Msg { double when; uint8_t b[3]; uint8_t len; };
    static constexpr int kSize = 4096;
    std::array<Msg, kSize> buf {};
    juce::AbstractFifo fifo { kSize };
    std::unique_ptr<juce::MidiOutput> port;
    std::function<void (const juce::MidiMessage&)> sink;
    juce::String portName;
    std::mutex outLock;
    mutable std::mutex sysexLock;
    std::deque<std::vector<uint8_t>> sysex;
    std::atomic<int> sentCount { 0 };
    std::vector<Msg> held;                           // taken from the queue, not due yet
    double sysexReadyAt = 0;

    void out (const juce::MidiMessage& m)                // (under outLock)
    {
        if (port != nullptr) { port->sendMessageNow (m); ++sentCount; }
        else if (sink != nullptr) { sink (m); ++sentCount; }
    }
    int pending() const { return fifo.getNumReady() + (int) held.size(); }

    void run() override
    {
        while (! threadShouldExit())
        {
            // short messages: everything in the queue moves to `held`, then whatever is due goes out in time order
            int s1, n1, s2, n2;
            const int ready = fifo.getNumReady();
            fifo.prepareToRead (ready, s1, n1, s2, n2);
            for (int k = 0; k < n1; ++k) held.push_back (buf[(size_t) (s1 + k)]);
            for (int k = 0; k < n2; ++k) held.push_back (buf[(size_t) (s2 + k)]);
            fifo.finishedRead (n1 + n2);
            const double now = juce::Time::getMillisecondCounterHiRes();
            std::stable_sort (held.begin(), held.end(), [] (const Msg& a, const Msg& b) { return a.when < b.when; });
            size_t done = 0;
            {
                const std::lock_guard<std::mutex> l (outLock);
                for (; done < held.size() && held[done].when <= now; ++done)
                {
                    const auto& m = held[done];
                    out (m.len == 1 ? juce::MidiMessage (m.b[0]) : m.len == 2 ? juce::MidiMessage (m.b[0], m.b[1]) : juce::MidiMessage (m.b[0], m.b[1], m.b[2]));
                }
            }
            held.erase (held.begin(), held.begin() + (long) done);
            // one SysEx dump at a time, then a pause before the next: about its time on the wire (3125 bytes a second)
            // and 80 ms more for the synth to store it; notes keep going out meanwhile
            if (juce::Time::getMillisecondCounterHiRes() >= sysexReadyAt)
            {
                std::vector<uint8_t> dump;
                {
                    const std::lock_guard<std::mutex> q (sysexLock);
                    if (! sysex.empty()) { dump = std::move (sysex.front()); sysex.pop_front(); }
                }
                if (! dump.empty())
                {
                    const std::lock_guard<std::mutex> l (outLock);
                    out (juce::MidiMessage::createSysExMessage (dump.data() + 1, (int) dump.size() - 2));
                    sysexReadyAt = juce::Time::getMillisecondCounterHiRes() + (double) dump.size() / 3.125 + 80.0;
                }
            }
            const double t = juce::Time::getMillisecondCounterHiRes();
            double next = held.empty() ? 50.0 : juce::jlimit (0.0, 50.0, held.front().when - t);
            if (sysexWaiting() > 0) next = juce::jmin (next, juce::jmax (1.0, sysexReadyAt - t));
            if (next >= 1.0) wait ((int) next);
        }
    }
};
