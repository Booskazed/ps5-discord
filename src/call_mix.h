// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include "audio_limiter.h"
#include "voice_audio_format.h"
extern "C" {
#include "prefs.h"
}

// One envelope per output stream; the call buffer is also the duck detector.
class CallMix
{
  public:
    void reset()
    {
        m_gameGain = 1;
        m_hold = 0;
        m_started = false;
        m_limiter = {};
        m_idleFrames = VAU_RATE * 700 / 1000;
    }
    // USB opts into game-only bypass with an empty call FIFO; other sinks retain
    // their existing limiter behavior.
    void process(float* game, const std::int16_t* call, std::size_t frames, bool call_fifo_empty = false)
    {
        const unsigned idleTime = VAU_RATE * 700 / 1000; // hold + release
        m_idleFrames = call_fifo_empty ? std::min<std::size_t>(idleTime, m_idleFrames + frames) : 0;
        const int mode = prefs_get("call_game_audio");
        bool talking = false;
        for (std::size_t i = 0; i < frames * 2; i++)
        {
            if (call[i] > 104 || call[i] < -104) // about -50 dBFS
            {
                talking = true;
                break;
            }
        }
        if (!m_started)
        {
            m_gameGain = mode == 0 ? 0 : 1;
            m_started = true;
        }
        const float attack = 1 - expf(-1.0f / (0.020f * VAU_RATE));
        const float release = 1 - expf(-1.0f / (0.400f * VAU_RATE));
        for (std::size_t i = 0; i < frames; i++)
        {
            if (talking)
                m_hold = VAU_RATE * 300 / 1000;
            else if (m_hold > 0)
                --m_hold;
            const float target = mode == 0 ? 0 : mode == 1 && m_hold > 0 ? 0.17782794f : 1; // -15 dB
            const float previous = m_gameGain;
            m_gameGain += (target - m_gameGain) * (target < m_gameGain ? attack : release);
            // Float release eventually stops advancing; finish at exact unity.
            if (call_fifo_empty && target == 1 && m_gameGain == previous) m_gameGain = 1;
            for (int ch = 0; ch < 2; ch++)
            {
                const std::size_t k = 2 * i + ch;
                game[k] = game[k] * m_gameGain + call[k] / 32768.0f;
            }
        }
        if (call_fifo_empty && m_idleFrames >= idleTime && !m_hold && m_gameGain == 1)
            m_limiter = {};
        else
            audio_limit(&m_limiter, game, frames, 2, VAU_RATE);
    }

  private:
    float m_gameGain = 1;
    int m_hold = 0;
    bool m_started = false;
    unsigned m_idleFrames = VAU_RATE * 700 / 1000;
    audio_limiter m_limiter{};
};

