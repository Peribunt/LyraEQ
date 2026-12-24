// SPDX-License-Identifier: GPL-2.0-or-later
#include "../hearing_playback.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <vector>

using namespace hearing::detail;

static double peak(const std::vector<float>& samples)
{
    double result = 0;
    for (float x : samples) {
        assert(std::isfinite(x));
        result = std::max(result,std::abs(double(x)));
    }
    return result;
}

static double rms(const std::vector<float>& samples, int channel)
{
    double energy = 0;
    for (int i=0;i<burstFrames;++i) {
        const double x = samples[2*i+channel];
        energy += x*x;
    }
    return std::sqrt(energy/burstFrames);
}

static void checkSpectrum(const std::vector<float>& samples, int hz)
{
    // Goertzel analysis over 64 cycles puts each requested center at bin 64.
    // Compare to total time-domain energy, including any out-of-band leakage.
    const int block = 64*burstRate/hz;
    const int frames = burstFrames/block*block;
    double total = 0, band = 0, strongest = 0;
    for (int i=0;i<frames;++i) {
        const double x = samples[2*i];
        total += x*x;
    }
    for (int k=54;k<=74;++k) {
        const double coefficient = 2*std::cos(6.283185307179586*k/block);
        double energy = 0;
        for (int start=0;start<frames;start+=block) {
            double a = 0, b = 0;
            for (int i=0;i<block;++i) {
                const double y = samples[2*(start+i)] + coefficient*a - b;
                b = a;
                a = y;
            }
            energy += 2*(a*a + b*b - coefficient*a*b)/block;
        }
        band += energy;
        strongest = std::max(strongest,energy);
    }
    assert(band>0.9*total);
    assert(strongest<0.6*total); // A pure reference tone is not noise.
}

static void steady(std::vector<float>& samples,const float* burst,int ear)
{
    BandLoop loop;
    loop.write(samples.data(),burst,burstFrames,ear,0);
    loop.write(samples.data(),burst,burstFrames,ear,0);
}

int main()
{
    Stimuli stimuli;
    assert(prepare(stimuli,{}));
    std::vector<float> left(2*burstFrames), right(2*burstFrames), pulse(2*burstFrames);
    const auto& reference = stimuli[3];
    const double ceiling = peak(reference), nominal = rms(reference,0);
    assert(ceiling<=std::pow(10.0,-24.0/20));
    assert(nominal>0.01);
    for (size_t index=0;index<stimuli.size();++index) {
        const int hz = hearing::frequencies[index];
        const auto* burst = stimuli[index].data();
        steady(left,burst,0);
        assert(peak(left)<=ceiling);
        assert(std::abs(rms(left,0)-nominal)<1e-7);
        assert(left[0]==0 && left[2*burstFrames-2]==0);
        for (int i=0;i<burstRate/200;++i) {
            assert(std::abs(left[2*i])<0.05*ceiling);
            assert(std::abs(left[2*(burstFrames-1-i)])<0.05*ceiling);
        }
        checkSpectrum(left,hz);
        steady(right,burst,1);
        for (int i=0;i<burstFrames;++i) {
            assert(left[2*i+1]==0 && right[2*i]==0 && right[2*i+1]==left[2*i]);
            if (hz==1000) assert(left[2*i]==reference[2*i] && left[2*i]==reference[2*i+1]);
        }

        // Move in both directions, then hold indefinitely. Packet boundaries
        // need not coincide with the end of a burst.
        BandLoop loop;
        loop.write(pulse.data(),burst,burstFrames,1,hearing::silenceDb);
        assert(peak(pulse)==0);
        for (int db : {hearing::floorDb,-37,-36,-64,0,6,-23,hearing::silenceDb,-23}) {
            constexpr int packet = 413;
            loop.write(pulse.data(),burst,packet,1,db);
            loop.write(pulse.data(),burst,burstFrames-packet,1,db);
            loop.write(pulse.data(),burst,burstFrames,1,db);
            assert(rms(pulse,0)==0 && peak(pulse)<=ceiling);
            if (db==hearing::silenceDb) assert(peak(pulse)==0);
            else {
                const double measured = 20*std::log10(rms(pulse,1)/nominal);
                assert(std::abs(measured-std::min(db,0))<1e-4);
            }
            if (db>=0) assert(pulse==right);
        }
    }

    // Reference and probes include the model, not per-burst normalization.
    Equalizer model;
    model.output = -6;
    model.bands = {{1000,-9,1,0,true,"L"},{250,-12,1,0,true,"R"}};
    Stimuli corrected;
    assert(prepare(corrected,model));
    // Even two octaves away, each bell's skirt still affects the other
    // frequency. Compare the narrow noise to its channel's center response.
    for (int ear : {0,1}) {
        const auto& band = model.bands[ear];
        BiQuad bell(BiQuad::PEAKING,band.db,band.hz,burstRate,band.q,false);
        for (size_t index : {1,3}) {
            const double expected = model.output + bell.gainAt(hearing::frequencies[index],burstRate);
            const double measured = 20*std::log10(rms(corrected[index],ear)/nominal);
            assert(std::abs(measured-expected)<.5);
        }
    }
    steady(pulse,corrected[1].data(),1);
    assert(rms(pulse,0)==0 && rms(pulse,1)==rms(corrected[1],1));

    // A hot curve must not defeat the peak ceiling or erase the channel difference.
    model.output = 18;
    assert(prepare(corrected,model));
    for (const auto& burst : corrected) assert(peak(burst)<=std::pow(10.0,-24.0/20));
    assert(rms(corrected[3],0)<.5*rms(corrected[3],1));

    // An absent endpoint must report failure, never play on the default device.
    hearing::Playback player;
    player.reference(L"",{});
    assert(player.busy() && !player.running());
    assert(!player.poll().empty() && !player.busy());
    player.playBand(L"",0,0);
    player.setLevel(-32);
    player.stop();
    assert(!player.busy() && player.poll().empty() && !player.running());
}
