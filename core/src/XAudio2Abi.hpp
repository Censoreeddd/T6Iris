#pragma once
// The parts of XAudio2 that the LED screens' sound uses, declared here in the layout of XAudio2.8 / 2.9 (xaudio2_9.dll, which
// Windows 10 and 11 have).
//
// <xaudio2.h> is not used on purpose. The DirectX June 2010 SDK's Include folder comes first on this project's include path,
// and the xaudio2.h in it is the 2.7 one. Its IXAudio2 lists the engine's methods in another order (GetDeviceCount,
// GetDeviceDetails and Initialize come before CreateSourceVoice), and its GetState takes no flags. Called through that header,
// the 2.9 DLL ran StartEngine where CreateSourceVoice was meant, said "succeeded" without making a voice, and the plugin then
// called a voice it did not have (a crash at the first sound, in the log of 2026-12-13).
//
// Every method of each interface is listed, in the order of the DLL's vtable (the order of the methods IS the interface):
//   IXAudio2         IUnknown (3), RegisterForCallbacks, UnregisterForCallbacks, CreateSourceVoice, CreateSubmixVoice,
//                    CreateMasteringVoice, StartEngine, StopEngine, CommitChanges, GetPerformanceData, SetDebugConfiguration
//   IXAudio2Voice    GetVoiceDetails ... DestroyVoice (19 methods, DestroyVoice is the 19th)
//   source voice     after those: Start, Stop, SubmitSourceBuffer, FlushSourceBuffers, Discontinuity, ExitLoop, GetState,
//                    SetFrequencyRatio, GetFrequencyRatio, SetSourceSampleRate
//   mastering voice  after those: GetChannelMask
// Parts that are never called are given plain pointer types.
#include <windows.h>
#include <unknwn.h>
#include <mmsystem.h>
#include <mmreg.h>

#define __XAUDIO2_INCLUDED__   // the real header, should anything include it later, is then skipped instead of clashing

using XAUDIO2_PROCESSOR = UINT32;
constexpr XAUDIO2_PROCESSOR XAUDIO2_DEFAULT_PROCESSOR = 0;   // XAUDIO2_USE_DEFAULT_PROCESSOR

constexpr UINT32 XAUDIO2_MAX_BUFFER_BYTES = 0x80000000u;
constexpr UINT32 XAUDIO2_VOICE_USEFILTER = 0x0008;
constexpr UINT32 XAUDIO2_LOOP_INFINITE = 255;
constexpr double XAUDIO2_MIN_FREQ_RATIO = 1.0 / 1024.0;
constexpr float XAUDIO2_DEFAULT_FREQ_RATIO = 2.0f;
constexpr UINT32 XAUDIO2_COMMIT_NOW = 0;
constexpr int XAUDIO2_CATEGORY_GAME_EFFECTS = 6;   // AUDIO_STREAM_CATEGORY AudioCategory_GameEffects, the engine's default

enum XAUDIO2_FILTER_TYPE : int { LowPassFilter = 0, BandPassFilter = 1, HighPassFilter = 2, NotchFilter = 3, LowPassOnePoleFilter = 4, HighPassOnePoleFilter = 5 };
struct XAUDIO2_FILTER_PARAMETERS { XAUDIO2_FILTER_TYPE Type; float Frequency; float OneOverQ; };

struct XAUDIO2_BUFFER
{
    UINT32 Flags;
    UINT32 AudioBytes;
    const BYTE* pAudioData;
    UINT32 PlayBegin, PlayLength;
    UINT32 LoopBegin, LoopLength;
    UINT32 LoopCount;
    void* pContext;
};

struct XAUDIO2_VOICE_STATE
{
    void* pCurrentBufferContext;
    UINT32 BuffersQueued;
    UINT64 SamplesPlayed;
};

struct IXAudio2Voice
{
    virtual void STDMETHODCALLTYPE GetVoiceDetails(void* pVoiceDetails) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetOutputVoices(const void* pSendList) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEffectChain(const void* pEffectChain) = 0;
    virtual HRESULT STDMETHODCALLTYPE EnableEffect(UINT32 EffectIndex, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual HRESULT STDMETHODCALLTYPE DisableEffect(UINT32 EffectIndex, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual void STDMETHODCALLTYPE GetEffectState(UINT32 EffectIndex, BOOL* pEnabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEffectParameters(UINT32 EffectIndex, const void* pParameters, UINT32 ParametersByteSize, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetEffectParameters(UINT32 EffectIndex, void* pParameters, UINT32 ParametersByteSize) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFilterParameters(const XAUDIO2_FILTER_PARAMETERS* pParameters, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual void STDMETHODCALLTYPE GetFilterParameters(XAUDIO2_FILTER_PARAMETERS* pParameters) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetOutputFilterParameters(IXAudio2Voice* pDestinationVoice, const XAUDIO2_FILTER_PARAMETERS* pParameters, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual void STDMETHODCALLTYPE GetOutputFilterParameters(IXAudio2Voice* pDestinationVoice, XAUDIO2_FILTER_PARAMETERS* pParameters) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetVolume(float Volume, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual void STDMETHODCALLTYPE GetVolume(float* pVolume) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetChannelVolumes(UINT32 Channels, const float* pVolumes, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual void STDMETHODCALLTYPE GetChannelVolumes(UINT32 Channels, float* pVolumes) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetOutputMatrix(IXAudio2Voice* pDestinationVoice, UINT32 SourceChannels, UINT32 DestinationChannels, const float* pLevelMatrix, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual void STDMETHODCALLTYPE GetOutputMatrix(IXAudio2Voice* pDestinationVoice, UINT32 SourceChannels, UINT32 DestinationChannels, float* pLevelMatrix) = 0;
    virtual void STDMETHODCALLTYPE DestroyVoice() = 0;
};

struct IXAudio2SourceVoice : IXAudio2Voice
{
    virtual HRESULT STDMETHODCALLTYPE Start(UINT32 Flags = 0, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual HRESULT STDMETHODCALLTYPE Stop(UINT32 Flags = 0, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual HRESULT STDMETHODCALLTYPE SubmitSourceBuffer(const XAUDIO2_BUFFER* pBuffer, const void* pBufferWMA = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE FlushSourceBuffers() = 0;
    virtual HRESULT STDMETHODCALLTYPE Discontinuity() = 0;
    virtual HRESULT STDMETHODCALLTYPE ExitLoop(UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual void STDMETHODCALLTYPE GetState(XAUDIO2_VOICE_STATE* pVoiceState, UINT32 Flags = 0) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetFrequencyRatio(float Ratio, UINT32 OperationSet = XAUDIO2_COMMIT_NOW) = 0;
    virtual void STDMETHODCALLTYPE GetFrequencyRatio(float* pRatio) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSourceSampleRate(UINT32 NewSourceSampleRate) = 0;
};

struct IXAudio2MasteringVoice : IXAudio2Voice
{
    virtual void STDMETHODCALLTYPE GetChannelMask(DWORD* pChannelMask) = 0;
};

struct IXAudio2 : IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE RegisterForCallbacks(void* pCallback) = 0;
    virtual void STDMETHODCALLTYPE UnregisterForCallbacks(void* pCallback) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSourceVoice(IXAudio2SourceVoice** ppSourceVoice, const WAVEFORMATEX* pSourceFormat, UINT32 Flags = 0,
        float MaxFrequencyRatio = XAUDIO2_DEFAULT_FREQ_RATIO, void* pCallback = nullptr, const void* pSendList = nullptr, const void* pEffectChain = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateSubmixVoice(void** ppSubmixVoice, UINT32 InputChannels, UINT32 InputSampleRate, UINT32 Flags = 0,
        UINT32 ProcessingStage = 0, const void* pSendList = nullptr, const void* pEffectChain = nullptr) = 0;
    virtual HRESULT STDMETHODCALLTYPE CreateMasteringVoice(IXAudio2MasteringVoice** ppMasteringVoice, UINT32 InputChannels = 0, UINT32 InputSampleRate = 0,
        UINT32 Flags = 0, LPCWSTR szDeviceId = nullptr, const void* pEffectChain = nullptr, int StreamCategory = XAUDIO2_CATEGORY_GAME_EFFECTS) = 0;
    virtual HRESULT STDMETHODCALLTYPE StartEngine() = 0;
    virtual void STDMETHODCALLTYPE StopEngine() = 0;
    virtual HRESULT STDMETHODCALLTYPE CommitChanges(UINT32 OperationSet) = 0;
    virtual void STDMETHODCALLTYPE GetPerformanceData(void* pPerfData) = 0;
    virtual void STDMETHODCALLTYPE SetDebugConfiguration(const void* pDebugConfiguration, void* pReserved = nullptr) = 0;
};
