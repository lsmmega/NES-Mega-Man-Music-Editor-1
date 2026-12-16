#pragma once

#include <FL/Fl_Widget.H>
#include <string>

// A lightweight bottom status bar showing timestamp, tempo, BPM and filename.
class StatusBar : public Fl_Widget
{
public:
    using ChannelToggleCallback =
        void (*)(int channel, bool enabled, void* userdata);

    StatusBar(int X, int Y, int W, int H);

    void setTimestamp(double seconds);
    void setDuration(double seconds);
    void setTempo(int tempo);
    void updateBpmFromTempo(int tempo);
    void setFilename(const std::string& filename);
    void setInfo(double seconds, int tempo, double bpm,
                 const std::string& filename);
    void setChannelToggleCallback(
        ChannelToggleCallback callback,
        void* userdata);

protected:
    void draw() override;
    int handle(int event) override;
private:
    std::string timestamp_ = "00:00.000";
    std::string duration_ = "00:00.000";
    std::string tempo_ = "—";
    std::string bpm_ = "—";
    std::string filename_ = "(no file)";

    bool channelEnabled_[4] = { true, true, true, true };

    ChannelToggleCallback channelToggleCallback_ = nullptr;
    void* channelToggleUserdata_ = nullptr;
};
