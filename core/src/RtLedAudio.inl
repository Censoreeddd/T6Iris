// XAudio2 mixes the positional mono tracks. The game timeline remains the playback clock.
IXAudio2* rtLedAudio = nullptr;
IXAudio2MasteringVoice* rtLedMaster = nullptr;
HMODULE rtLedAudioDll = nullptr;
bool rtLedAudioAttempted = false;

void ReleaseRtLedAudio()
{
    ReleaseRtLedVideo();
    if (rtLedMaster) rtLedMaster->DestroyVoice();
    rtLedMaster = nullptr;
    SafeRelease(rtLedAudio);
    if (rtLedAudioDll) FreeLibrary(rtLedAudioDll);
    rtLedAudioDll = nullptr;
    rtLedAudioAttempted = false;
}

bool InitRtLedAudio()
{
    if (std::exchange(rtLedAudioAttempted, true)) return rtLedMaster != nullptr;
    rtLedAudioDll = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using MakeEngine = HRESULT (WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
    const auto create = rtLedAudioDll
        ? reinterpret_cast<MakeEngine>(GetProcAddress(rtLedAudioDll, "XAudio2Create")) : nullptr;
    if (!create || FAILED(create(&rtLedAudio, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
        FAILED(rtLedAudio->CreateMasteringVoice(&rtLedMaster, 2, rtLedSampleRate)) || !rtLedMaster) {   // (a "success" that made no voice is no success)
        LOG_WARN("LED Screens: XAudio2 could not open the playback device");
        return false;
    }
    return true;
}

bool RtLedAudioBlocked(glm::vec3 listener, glm::vec3 speaker)
{
    if (!rtCpu || rtCpu->nodes.empty()) return false;
    const auto delta = speaker - listener;
    const float distance = glm::length(delta);
    if (distance < 8) return false;
    const auto ray = delta / distance;
    const float limit = distance - 2;
    const glm::vec3 inv(1 / (ray.x + std::copysign(1e-8f, ray.x)),
                        1 / (ray.y + std::copysign(1e-8f, ray.y)),
                        1 / (ray.z + std::copysign(1e-8f, ray.z)));
    std::vector<std::uint32_t> stack;
    stack.reserve(64);
    stack.push_back(0);
    while (!stack.empty()) {
        const auto& n = rtCpu->nodes[stack.back()];
        stack.pop_back();
        const auto p = (n.lo - listener) * inv, q = (n.hi - listener) * inv;
        const auto lo = glm::min(p, q), hi = glm::max(p, q);
        if (std::max({2.0f, lo.x, lo.y, lo.z}) > std::min({limit, hi.x, hi.y, hi.z})) continue;
        const auto a = std::bit_cast<std::uint32_t>(n.a), count = std::bit_cast<std::uint32_t>(n.b);
        if (count == 0) {
            stack.push_back(a);
            stack.push_back(a+1);
            continue;
        }
        for (std::size_t i = 3ull*a; i < 3ull*(a+count); i += 3)
            if (LabTriangleDistance(listener, ray, glm::vec3(rtCpu->tris[i]),
                                    glm::vec3(rtCpu->tris[i+1]), glm::vec3(rtCpu->tris[i+2])) < limit) return true;
    }
    return false;
}

bool ReadRtLedAudio(RtLedPlayer& p)
{
    if (std::exchange(p.audioChecked, true)) return !p.pcm.empty();
    std::ifstream file(RtLedCachePath(p.binding.asset, ".pcm"), std::ios::binary | std::ios::ate);
    if (!file) return false;
    const auto size = static_cast<std::int64_t>(file.tellg());
    const auto expected = p.frameCount * (rtLedSampleRate / rtLedFps) * sizeof(std::int16_t);
    if (size <= 0 || std::uint64_t(size) != expected || std::uint64_t(size) > XAUDIO2_MAX_BUFFER_BYTES)
        return false;
    p.pcm.resize(static_cast<std::size_t>(size) / sizeof(std::int16_t));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(p.pcm.data()), static_cast<std::streamsize>(size))) p.pcm.clear();
    return !p.pcm.empty();
}

bool StartRtLedVoice(RtLedPlayer& p, std::uint64_t at)
{
    StopRtLedVoice(p);
    WAVEFORMATEX format{WAVE_FORMAT_PCM, 1, rtLedSampleRate, rtLedSampleRate * 2, 2, 16, 0};
    if (FAILED(rtLedAudio->CreateSourceVoice(&p.voice, &format, XAUDIO2_VOICE_USEFILTER, 4.0f)) || !p.voice) return false;
    XAUDIO2_BUFFER buffer{};
    buffer.AudioBytes = static_cast<UINT32>(p.pcm.size() * sizeof(std::int16_t));
    buffer.pAudioData = reinterpret_cast<const BYTE*>(p.pcm.data());
    if (at) {
        buffer.PlayBegin = static_cast<UINT32>(at);
        if (FAILED(p.voice->SubmitSourceBuffer(&buffer))) { StopRtLedVoice(p); return false; }
        buffer.PlayBegin = 0;
    }
    buffer.LoopCount = XAUDIO2_LOOP_INFINITE;
    if (FAILED(p.voice->SubmitSourceBuffer(&buffer))) { StopRtLedVoice(p); return false; }
    p.audioStart = at;
    return true;
}

void UpdateRtLedAudio(glm::vec3 listener, glm::vec3 left, bool usable)
{
    static auto last = std::chrono::steady_clock::now(), progress = last;
    static std::uint32_t previousTick = 0;
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::chrono::duration<float>(now - last).count();
    last = now;
    const auto tick = usable ? Components::Playback::GetTimelineTick() : 0;
    if (tick != previousTick) progress = now;
    const bool seek = tick < previousTick || std::uint64_t(tick) > std::uint64_t(previousTick) + std::uint64_t(120 + dt * 4000);
    previousTick = tick;
    const bool running = usable && rtSettings.ledFrame < 0 && !Components::Playback::IsPaused()
        && now - progress < std::chrono::milliseconds(120);
    float rate = 1;
    if (running) {
        const auto timescale = Mod::GetGameInterface()->GetDvar("timescale");
        if (timescale && timescale->value) rate = timescale->value->floating_point;
    }
    for (auto& [_, p] : rtLedPlayers) {
        if (!running || rate < 0.02f || !p.active || !p.binding.sound || p.binding.volume <= 0 ||
            !ReadRtLedAudio(p) || !InitRtLedAudio()) {
            StopRtLedVoice(p);
            p.mixReady = false;
            continue;
        }
        const auto count = std::int64_t(p.pcm.size());
        const auto want = std::int64_t(tick) * (rtLedSampleRate / 1000) % count;
        XAUDIO2_VOICE_STATE state{};
        if (p.voice) p.voice->GetState(&state);
        const auto actual = std::int64_t((p.audioStart + state.SamplesPlayed) % count);
        const auto signedError = (want - actual + count + count/2) % count - count/2;
        const bool start = !p.voice || !state.BuffersQueued || seek || std::abs(signedError) > rtLedSampleRate * 0.085f;
        if (start && !StartRtLedVoice(p, want)) continue;

        const auto offset = p.panel.center - listener;
        const float distance = glm::length(offset);
        const float pan = std::clamp(-glm::dot(offset, left) / std::max(distance, 40.0f), -1.0f, 1.0f);
        const auto speaker = p.panel.center + p.panel.normal * (glm::dot(listener - p.panel.center, p.panel.normal) >= 0 ? 3.0f : -3.0f);
        p.occluded = distance < 2000 && RtLedAudioBlocked(listener, speaker);
        const float gain = p.binding.volume / (1 + (distance / 155.0f) * (distance / 155.0f)) * (p.occluded ? 0.32f : 1);
        const float blend = p.mixReady ? 1 - std::exp(-dt * 11) : 1;
        p.mixReady = true;
        p.pan = std::lerp(p.pan, pan, blend);
        p.gain = std::lerp(p.gain, gain, blend);
        p.filter = std::lerp(p.filter, p.occluded ? 0.19f : 1.0f, blend);
        float channels[2] = {std::sqrt(0.5f * (1 - p.pan)), std::sqrt(0.5f * (1 + p.pan))};
        p.voice->SetOutputMatrix(rtLedMaster, 1, 2, channels);
        p.voice->SetVolume(p.gain);
        const XAUDIO2_FILTER_PARAMETERS filter{LowPassFilter, p.filter, 1};
        p.voice->SetFilterParameters(&filter);
        const float correction = start ? 0 : std::clamp(float(signedError) / rtLedSampleRate * 0.6f, -0.04f, 0.04f);
        p.voice->SetFrequencyRatio(std::clamp(rate + correction, static_cast<float>(XAUDIO2_MIN_FREQ_RATIO), 4.0f));
        if (start) p.voice->Start();
    }
    if (std::exchange(rtSettings.ledAudioStatus, false)) {
        if (rtLedPlayers.empty()) LOG_INFO("LED audio: no bound screens");
        for (auto& [_, p] : rtLedPlayers) {
            XAUDIO2_VOICE_STATE s{};
            if (p.voice) p.voice->GetState(&s);
            LOG_INFO("LED audio: {} tick {} frame {} playing {} samples {} position {} pan {:.3f} gain {:.3f} occluded {}",
                p.binding.label, tick, p.lastFrame, p.voice != nullptr, s.SamplesPlayed,
                p.pcm.empty() ? 0 : (p.audioStart + s.SamplesPlayed) % p.pcm.size(), p.pan, p.gain, p.occluded);
        }
    }
}
