/*
	This file is part of EqualizerAPO, a system-wide equalizer.
	Copyright (C) 2012  Jonas Thedering

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

	This program is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License along
	with this program; if not, write to the Free Software Foundation, Inc.,
	51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "stdafx.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <shellapi.h>
#include <comdef.h>

#include "DeviceAPOInfo.h"
#include "VoicemeeterAPOInfo.h"

#include "helpers/StringHelper.h"
#include "helpers/RegistryHelper.h"
#include "helpers/LogHelper.h"

using namespace std;

#define protectedDGKeyPath L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Audio"
#define protectedDGValueName L"DisableProtectedAudioDG"
#define apoRegistrationKeyPath L"HKEY_CLASSES_ROOT\\AudioEngine\\AudioProcessingObjects"
#define clsidKeyPath L"HKEY_CLASSES_ROOT\\CLSID"
#define commonKeyPath L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\MMDevices\\Audio"
#define renderKeyPath commonKeyPath L"\\Render"
#define captureKeyPath commonKeyPath L"\\Capture"
#define childApoPath APP_REGPATH L"\\Child APOs"
static const wchar_t* preMixChildGuidValueName = L"PreMixChild";
static const wchar_t* postMixChildGuidValueName = L"PostMixChild";
static const wchar_t* allowSilentBufferValueName = L"AllowSilentBufferModification";
static const wchar_t* disableAutoAdjustValueName = L"DisableAutomaticAdjustment";
static const wchar_t* versionValueName = L"Version";
static const wchar_t* connectionValueName = L"{a45c254e-df1c-4efd-8020-67d146a850e0},2";
static const wchar_t* deviceValueName = L"{b3f8fa53-0004-438e-9003-51a46e139bfc},6";
static const wchar_t* combinedDeviceValueName = L"{b3f8fa53-0004-438e-9003-51a46e139bfc},41";
static const wchar_t* formatValueName = L"{f19f064d-082c-4e27-bc73-6882a1bb8e4c},0";
static const wchar_t* channelMaskValueName = L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},3";
static const wchar_t* lfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},1";
static const wchar_t* gfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},2";
static const wchar_t* sfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},5";
static const wchar_t* mfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},6";
static const wchar_t* efxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},7";
static const wchar_t* multiSfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},13";
static const wchar_t* multiMfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},14";
static const wchar_t* multiEfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},15";
static const unsigned allGuidValueNameCount = 5;
static const wchar_t* allGuidValueNames[] = {lfxGuidValueName, gfxGuidValueName, sfxGuidValueName, mfxGuidValueName, efxGuidValueName};
enum GuidValueIndices
{
	LFX_INDEX = 0,
	GFX_INDEX = 1,
	SFX_INDEX = 2,
	MFX_INDEX = 3,
	EFX_INDEX = 4
};
static const wchar_t* fxTitleValueName = L"{b725f130-47ef-101a-a5f1-02608c9eebac},10";
static const wchar_t* sfxProcessingModesValueName = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},5";
static const wchar_t* mfxProcessingModesValueName = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},6";
static const wchar_t* efxProcessingModesValueName = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},7";
// The driver's original mode lists, saved so uninstall can put them back.
static const wchar_t* savedSfxModesValueName = L"SfxProcessingModes";
static const wchar_t* savedMfxModesValueName = L"MfxProcessingModes";
static const wchar_t* savedEfxModesValueName = L"EfxProcessingModes";
// Offloaded streams (hardware offload, as Chrome requests for media playback
// on capable devices) do not pass through SFX/MFX/EFX: they run the offload
// stream and mode effects instead. Without Equalizer APO in these slots an
// offloaded stream plays without processing. LFX/GFX installations are not
// affected because legacy effects keep the endpoint from offloading.
static const wchar_t* offloadSfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},11";
static const wchar_t* offloadMfxGuidValueName = L"{d04e05a6-594b-4fb6-a80d-01af5eed7d1d},12";
static const wchar_t* offloadSfxProcessingModesValueName = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},11";
static const wchar_t* offloadMfxProcessingModesValueName = L"{d3993a3f-99c2-4402-b5ec-a92a0367664b},12";
static const wchar_t* savedOffloadSfxModesValueName = L"OffloadSfxProcessingModes";
static const wchar_t* savedOffloadMfxModesValueName = L"OffloadMfxProcessingModes";

// Every signal processing mode except RAW (ksmedia.h). A stream's category
// selects its mode when the driver supports that mode: Chrome's media streams
// (AudioCategory_Media) can run in MEDIA mode, calls in COMMUNICATIONS mode.
// Modes the driver does not support are ignored; RAW is left out because an
// app asks for it precisely to get no effects.
static const wchar_t* const effectProcessingModes[] = {
	L"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}", // DEFAULT
	L"{4780004E-7133-41D8-8C74-660DADD2C0EE}", // MEDIA
	L"{B26FEB0D-EC94-477C-9494-D1AB8E753F6E}", // MOVIE
	L"{98951333-B9CD-48B1-A0A3-FF40682D73F7}", // COMMUNICATIONS
	L"{FC1CFC9B-B9D6-4CFA-B5E0-4BB2166878B2}", // SPEECH
	L"{9CF2A70B-F377-403B-BD6B-360863E0355C}", // NOTIFICATION
	L"{28941CBA-3BE6-4A78-9A76-30FD91559B64}", // FAR_FIELD_SPEECH
};

// Streaming effects are mode-gated: the engine only activates an APO whose slot
// declares the mode the stream is running in. With only DEFAULT declared, a
// stream in MEDIA or COMMUNICATIONS mode (on drivers that support those modes)
// gets no effect in SFX/MFX/EFX, while LFX/GFX, which are not mode-gated, still
// process it. We only add modes the driver itself declares in one of its own
// lists: a mode the driver lists is one its pins support, while declaring a
// mode the driver does not support can make the endpoint fail to start (seen on
// a Realtek driver with composite effects: GetMixFormat failed with
// AUDCLNT_E_UNSUPPORTED_FORMAT and the device played nothing).
static const wchar_t* const allModeValueNames[] = {sfxProcessingModesValueName, mfxProcessingModesValueName, efxProcessingModesValueName,
	offloadSfxProcessingModesValueName, offloadMfxProcessingModesValueName};
static const wchar_t* const allSavedModeValueNames[] = {savedSfxModesValueName, savedMfxModesValueName, savedEfxModesValueName,
	savedOffloadSfxModesValueName, savedOffloadMfxModesValueName};

static bool containsMode(const vector<wstring>& modes, const wstring& mode)
{
	for (const wstring& m : modes)
		if (_wcsicmp(m.c_str(), mode.c_str()) == 0)
			return true;
	return false;
}

static bool readModeList(const wstring& keyPath, const wchar_t* modeValueName, vector<wstring>& modes)
{
	modes.clear();
	if (!RegistryHelper::valueExists(keyPath + L"\\FxProperties", modeValueName))
		return false;
	try
	{
		modes = RegistryHelper::readMultiValue(keyPath + L"\\FxProperties", modeValueName);
	}
	catch (RegistryException e)
	{
		LogFStatic(L"Could not read processing modes: %s", e.getMessage().c_str());
		modes.clear();
	}
	return true;
}

// The driver's own list for a slot: the copy saved at the first install that
// merged into it, otherwise what the registry holds now.
static vector<wstring> originalProcessingModes(const wstring& keyPath, const wstring& childKeyPath, const wchar_t* modeValueName, const wchar_t* savedValueName)
{
	vector<wstring> modes;
	if (RegistryHelper::keyExists(childKeyPath) && RegistryHelper::valueExists(childKeyPath, savedValueName))
	{
		try
		{
			modes = StringHelper::split(RegistryHelper::readValue(childKeyPath, savedValueName), L';');
		}
		catch (RegistryException e)
		{
			modes.clear();
		}
		return modes;
	}
	readModeList(keyPath, modeValueName, modes);
	return modes;
}

// DEFAULT plus every mode we merge that the driver declares in any of its lists.
static vector<wstring> driverDeclaredModes(const wstring& keyPath, const wstring& childKeyPath)
{
	vector<wstring> declared;
	for (size_t i = 0; i < sizeof(allModeValueNames) / sizeof(allModeValueNames[0]); i++)
		for (const wstring& mode : originalProcessingModes(keyPath, childKeyPath, allModeValueNames[i], allSavedModeValueNames[i]))
			if (!containsMode(declared, mode))
				declared.push_back(mode);

	vector<wstring> result;
	for (const wchar_t* mode : effectProcessingModes)
		if (mode == effectProcessingModes[0] || containsMode(declared, mode))
			result.push_back(mode);
	return result;
}

// The list a slot should hold while Equalizer APO is installed in it: the
// driver's original list plus the modes it declares elsewhere.
static vector<wstring> wantedProcessingModes(const wstring& keyPath, const wstring& childKeyPath, const wchar_t* modeValueName, const wchar_t* savedValueName)
{
	vector<wstring> modes = originalProcessingModes(keyPath, childKeyPath, modeValueName, savedValueName);
	for (const wstring& mode : driverDeclaredModes(keyPath, childKeyPath))
		if (!containsMode(modes, mode))
			modes.push_back(mode);
	return modes;
}

static void mergeProcessingMode(const wstring& keyPath, const wstring& childKeyPath, const wchar_t* modeValueName, const wchar_t* savedValueName)
{
	// The wanted list is computed before the original is saved, so it is based
	// on the saved original on a reinstall (dropping modes an earlier version
	// added) and on the current value on a first install.
	const vector<wstring> wanted = wantedProcessingModes(keyPath, childKeyPath, modeValueName, savedValueName);

	vector<wstring> current;
	const bool existed = readModeList(keyPath, modeValueName, current);
	// Save only the first time: on a reinstall the value already holds the
	// list we merged, and saving that would lose the driver's original. An
	// empty saved list means there was none, so uninstalling deletes ours.
	if ((!existed || !current.empty()) && !(RegistryHelper::keyExists(childKeyPath) && RegistryHelper::valueExists(childKeyPath, savedValueName)))
		RegistryHelper::writeValue(childKeyPath, savedValueName, StringHelper::join(current, L";"));

	if (existed && current == wanted)
		return;
	RegistryHelper::writeMultiValue(keyPath + L"\\FxProperties", modeValueName, wanted);
}

// True when the slot's processing-mode list is exactly the one install writes.
static bool processingModesComplete(const wstring& keyPath, const wstring& childKeyPath, const wchar_t* modeValueName, const wchar_t* savedValueName)
{
	vector<wstring> current;
	if (!readModeList(keyPath, modeValueName, current))
		return false;
	const vector<wstring> wanted = wantedProcessingModes(keyPath, childKeyPath, modeValueName, savedValueName);
	if (current.size() != wanted.size())
		return false;
	for (const wstring& mode : wanted)
		if (!containsMode(current, mode))
			return false;
	return true;
}

static bool isOwnApoGuid(const wstring& guid)
{
	return _wcsicmp(guid.c_str(), RegistryHelper::getGuidString(EQUALIZERAPO_PRE_MIX_GUID).c_str()) == 0
		|| _wcsicmp(guid.c_str(), RegistryHelper::getGuidString(EQUALIZERAPO_POST_MIX_GUID).c_str()) == 0
		|| _wcsicmp(guid.c_str(), RegistryHelper::getGuidString(EQUALIZERAPO_OFFLOAD_PRE_MIX_GUID).c_str()) == 0
		|| _wcsicmp(guid.c_str(), RegistryHelper::getGuidString(EQUALIZERAPO_OFFLOAD_POST_MIX_GUID).c_str()) == 0;
}

// Puts our APO into an offload slot. The driver's original value (or its
// absence) is kept in the child key under the slot's name, once.
static void installOffloadSlot(const wstring& keyPath, const wstring& childKeyPath, const wchar_t* slotValueName, const GUID& apoGuid)
{
	if (!RegistryHelper::valueExists(childKeyPath, slotValueName))
	{
		wstring original = APOGUID_NOVALUE;
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", slotValueName))
		{
			original = RegistryHelper::readValue(keyPath + L"\\FxProperties", slotValueName);
			if (isOwnApoGuid(original))
				original = APOGUID_NOVALUE;
		}
		RegistryHelper::writeValue(childKeyPath, slotValueName, original);
	}
	RegistryHelper::writeValue(keyPath + L"\\FxProperties", slotValueName, RegistryHelper::getGuidString(apoGuid));
}

static void restoreOffloadSlot(const wstring& keyPath, const wstring& childKeyPath, const wchar_t* slotValueName)
{
	wstring original = APOGUID_NOVALUE;
	if (RegistryHelper::keyExists(childKeyPath) && RegistryHelper::valueExists(childKeyPath, slotValueName))
		original = RegistryHelper::readValue(childKeyPath, slotValueName);
	else if (!(RegistryHelper::valueExists(keyPath + L"\\FxProperties", slotValueName)
		&& isOwnApoGuid(RegistryHelper::readValue(keyPath + L"\\FxProperties", slotValueName))))
		return; // not ours: leave the driver's value alone

	if (original == APOGUID_NOVALUE || original == APOGUID_NOKEY || original.empty())
	{
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", slotValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", slotValueName);
	}
	else
		RegistryHelper::writeValue(keyPath + L"\\FxProperties", slotValueName, original);
}

// The driver's own legacy offload effect in a slot (saved at the first install
// that used the slot, otherwise the current value), or "" when it has none.
// Only such a slot gets our offload instance: a driver without one either does
// not offload or registers its offload effects as composite effects, and an
// extra legacy offload effect next to those broke a Realtek endpoint.
static wstring driverOffloadEffect(const wstring& keyPath, const wstring& childKeyPath, const wchar_t* slotValueName)
{
	wstring original;
	if (RegistryHelper::keyExists(childKeyPath) && RegistryHelper::valueExists(childKeyPath, slotValueName))
		original = RegistryHelper::readValue(childKeyPath, slotValueName);
	else if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", slotValueName))
		original = RegistryHelper::readValue(keyPath + L"\\FxProperties", slotValueName);
	if (original == APOGUID_NOVALUE || original == APOGUID_NOKEY || isOwnApoGuid(original))
		return L"";
	return original;
}

static void restoreProcessingMode(const wstring& keyPath, const wstring& childKeyPath, const wchar_t* modeValueName, const wchar_t* savedValueName)
{
	if (!RegistryHelper::keyExists(childKeyPath) || !RegistryHelper::valueExists(childKeyPath, savedValueName))
		return;

	vector<wstring> modes;
	try
	{
		modes = StringHelper::split(RegistryHelper::readValue(childKeyPath, savedValueName), L';');
	}
	catch (RegistryException e)
	{
		LogFStatic(L"Could not restore processing modes: %s", e.getMessage().c_str());
		return;
	}

	if (modes.empty())
	{
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", modeValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", modeValueName);
	}
	else
		RegistryHelper::writeMultiValue(keyPath + L"\\FxProperties", modeValueName, modes);
}
static const wchar_t* disableEnhancementsValueName = L"{1da5d803-d492-4edd-8c23-e0c0ffee7f0e},5";
static const wchar_t* installVersion = L"2";
static PROPERTYKEY guidPropertyKey = {{0x1da5d803, 0xd492, 0x4edd, 0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}, 4};

vector<shared_ptr<AbstractAPOInfo>> DeviceAPOInfo::loadAllInfos(bool input)
{
	vector<shared_ptr<AbstractAPOInfo>> result;

	vector<wstring> deviceGuidStrings = RegistryHelper::enumSubKeys(input ? captureKeyPath : renderKeyPath);
	wstring defaultDeviceGuid = getDefaultDevice(input);
	for (vector<wstring>::iterator it = deviceGuidStrings.begin(); it != deviceGuidStrings.end(); it++)
	{
		wstring deviceGuidString = *it;

		shared_ptr<DeviceAPOInfo> info = make_shared<DeviceAPOInfo>();
		if (info->load(deviceGuidString, defaultDeviceGuid))
		{
			info->selectedInstallState = info->currentInstallState;
			result.push_back(move(info));
		}
	}

	if (!input)
		VoicemeeterAPOInfo::prependInfos(result);

	return result;
}

wstring DeviceAPOInfo::getDefaultDevice(bool input, int role)
{
	wstring result;

	IMMDeviceEnumerator* enumerator = NULL;
	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
	if (SUCCEEDED(hr))
	{
		IMMDevice* endPoint = NULL;
		hr = enumerator->GetDefaultAudioEndpoint(input ? eCapture : eRender, (ERole)role, &endPoint);
		if (SUCCEEDED(hr))
		{
			IPropertyStore* propertyStore = NULL;
			hr = endPoint->OpenPropertyStore(STGM_READ, &propertyStore);
			if (SUCCEEDED(hr))
			{
				PROPVARIANT variant;
				PropVariantInit(&variant);
				hr = propertyStore->GetValue(guidPropertyKey, &variant);
				if (SUCCEEDED(hr))
				{
					result = variant.pwszVal;
					PropVariantClear(&variant);
				}
				propertyStore->Release();
			}
			endPoint->Release();
		}
		enumerator->Release();
	}

	return result;
}

bool DeviceAPOInfo::checkProtectedAudioDG(bool fix)
{
	bool result = true;

	if (!RegistryHelper::valueExists(protectedDGKeyPath, protectedDGValueName) || RegistryHelper::readDWORDValue(protectedDGKeyPath, protectedDGValueName) != 1)
	{
		result = false;

		if (fix)
			RegistryHelper::writeDWORDValue(protectedDGKeyPath, protectedDGValueName, 1);
	}

	return result;
}

bool DeviceAPOInfo::checkAPORegistration(bool fix)
{
	bool result = true;

	if (!RegistryHelper::keyExists(apoRegistrationKeyPath L"\\" + RegistryHelper::getGuidString(EQUALIZERAPO_PRE_MIX_GUID))
		|| !RegistryHelper::keyExists(apoRegistrationKeyPath L"\\" + RegistryHelper::getGuidString(EQUALIZERAPO_POST_MIX_GUID))
		|| !RegistryHelper::keyExists(clsidKeyPath L"\\" + RegistryHelper::getGuidString(EQUALIZERAPO_PRE_MIX_GUID))
		|| !RegistryHelper::keyExists(clsidKeyPath L"\\" + RegistryHelper::getGuidString(EQUALIZERAPO_POST_MIX_GUID))
		|| !RegistryHelper::keyExists(apoRegistrationKeyPath L"\\" + RegistryHelper::getGuidString(EQUALIZERAPO_OFFLOAD_PRE_MIX_GUID))
		|| !RegistryHelper::keyExists(apoRegistrationKeyPath L"\\" + RegistryHelper::getGuidString(EQUALIZERAPO_OFFLOAD_POST_MIX_GUID))
		|| !RegistryHelper::keyExists(clsidKeyPath L"\\" + RegistryHelper::getGuidString(EQUALIZERAPO_OFFLOAD_PRE_MIX_GUID))
		|| !RegistryHelper::keyExists(clsidKeyPath L"\\" + RegistryHelper::getGuidString(EQUALIZERAPO_OFFLOAD_POST_MIX_GUID)))
	{
		result = false;

		if (fix)
		{
			wchar_t path[MAX_PATH];
			if (GetModuleFileNameW(NULL, path, MAX_PATH) != 0)
			{
				PathRemoveFileSpecW(path);
				wstring params = wstring(L"/s \"") + path + L"\\EqualizerAPO.dll\"";
				ShellExecuteW(NULL, L"open", L"regsvr32.exe", params.c_str(), NULL, SW_SHOWNORMAL);
			}
		}
	}

	return result;
}

bool DeviceAPOInfo::load(const wstring& deviceGuid, wstring defaultDeviceGuid)
{
	wstring keyPath;
	if (RegistryHelper::keyExists(renderKeyPath L"\\" + deviceGuid))
	{
		keyPath = renderKeyPath L"\\" + deviceGuid;
		input = false;
	}
	else
	{
		keyPath = captureKeyPath L"\\" + deviceGuid;
		input = true;
	}

	unsigned long deviceState = RegistryHelper::readDWORDValue(keyPath, L"DeviceState");
	if (deviceState & DEVICE_STATE_NOTPRESENT)
		return false;
	// somehow, disabled devices do not actually use DEVICE_STATE_DISABLED in registry but 0x10000000
	disabled = deviceState & DEVICE_STATE_DISABLED || deviceState & 0x10000000;
	unplugged = deviceState & DEVICE_STATE_UNPLUGGED;

	this->deviceGuid = deviceGuid;

	connectionName = RegistryHelper::readValue(keyPath + L"\\Properties", connectionValueName);
	deviceName = RegistryHelper::readValue(keyPath + L"\\Properties", deviceValueName);

	channelCount = 0;
	sampleRate = 0;
	channelMask = 0;
	if (RegistryHelper::valueExists(keyPath + L"\\Properties", formatValueName))
	{
		std::vector<unsigned char> format = RegistryHelper::readBinaryValue(keyPath + L"\\Properties", formatValueName);
		if (format.size() >= sizeof(WAVEFORMATEX) + 8)
		{
			WAVEFORMATEX* waveFormat = (WAVEFORMATEX*)&format[8];
			channelCount = waveFormat->nChannels;
			sampleRate = waveFormat->nSamplesPerSec;
			if (waveFormat->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
			{
				WAVEFORMATEXTENSIBLE* waveFormatExtensible = (WAVEFORMATEXTENSIBLE*)waveFormat;
				channelMask = waveFormatExtensible->dwChannelMask;
			}
		}
	}
	if (channelMask == 0 && RegistryHelper::valueExists(keyPath + L"\\Properties", channelMaskValueName))
		channelMask = RegistryHelper::readDWORDValue(keyPath + L"\\Properties", channelMaskValueName);

	if (defaultDeviceGuid == L"")
		defaultDeviceGuid = getDefaultDevice(input);

	GUID guid1, guid2;
	if (SUCCEEDED(CLSIDFromString(deviceGuid.c_str(), &guid1)) && SUCCEEDED(CLSIDFromString(defaultDeviceGuid.c_str(), &guid2)))
		defaultDevice = (guid1 == guid2) != 0;
	else
		defaultDevice = false;

	enhancementsDisabled = false;
	if (RegistryHelper::keyExists(keyPath + L"\\FxProperties") && RegistryHelper::valueExists(keyPath + L"\\FxProperties", disableEnhancementsValueName))
		enhancementsDisabled = RegistryHelper::readDWORDValue(keyPath + L"\\FxProperties", disableEnhancementsValueName) != 0;

	installed = false;
	streamSlotsOutdated = false;
	currentInstallState.installMode = INSTALL_LFX_GFX;
	version = L"0";
	preMixChildGuid = L"";
	postMixChildGuid = L"";
	offloadPreMixChildGuid = L"";
	offloadPostMixChildGuid = L"";
	currentInstallState.installPreMix = true;
	currentInstallState.installPostMix = !input;
	currentInstallState.useOriginalAPOPreMix = true;
	currentInstallState.useOriginalAPOPostMix = !input;
	currentInstallState.allowSilentBufferModification = false;
	currentInstallState.autoAdjust = true;

	if (!RegistryHelper::keyExists(keyPath + L"\\FxProperties"))
	{
		for (int i = 0; i < allGuidValueNameCount; i++)
			originalApoGuids[i] = APOGUID_NOKEY;
	}
	else
	{
		for (int i = 0; i < allGuidValueNameCount; i++)
		{
			if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", allGuidValueNames[i]))
			{
				wstring originalApoGuid = RegistryHelper::readValue(keyPath + L"\\FxProperties", allGuidValueNames[i]);
				if (isOwnApoGuid(originalApoGuid))
					originalApoGuid = APOGUID_NOVALUE;
				originalApoGuids[i] = originalApoGuid;
			}
			else
			{
				originalApoGuids[i] = APOGUID_NOVALUE;
			}
		}

		bool found = false;
		bool foundAt[allGuidValueNameCount];
		for (int i = 0; i < allGuidValueNameCount; i++)
		{
			foundAt[i] = false;

			if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", allGuidValueNames[i]))
			{
				wstring apoGuidString = RegistryHelper::readValue(keyPath + L"\\FxProperties", allGuidValueNames[i]);

				GUID apoGuid;
				if (SUCCEEDED(CLSIDFromString(apoGuidString.c_str(), &apoGuid)))
				{
					if (apoGuid == EQUALIZERAPO_PRE_MIX_GUID || apoGuid == EQUALIZERAPO_POST_MIX_GUID)
					{
						foundAt[i] = true;
						found = true;
					}
				}
			}
		}

		if (found)
		{
			installed = true;

			if (RegistryHelper::keyExists(childApoPath L"\\" + deviceGuid))
			{
				if (RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, versionValueName))
				{
					version = RegistryHelper::readValue(childApoPath L"\\" + deviceGuid, versionValueName);
					if (version != installVersion)
						throw RegistryException(L"Unsupported version of APO installation detected! Please uninstall newer Equalizer APO before using this version of Device Selector.");
				}
				else
				{
					version = L"1";
				}

				for (int i = 0; i < allGuidValueNameCount; i++)
				{
					if (RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, allGuidValueNames[i]))
						originalApoGuids[i] = RegistryHelper::readValue(childApoPath L"\\" + deviceGuid, allGuidValueNames[i]);
				}

				if (version == installVersion)
				{
					if (RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, preMixChildGuidValueName))
						preMixChildGuid = RegistryHelper::readValue(childApoPath L"\\" + deviceGuid, preMixChildGuidValueName);
					if (RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, postMixChildGuidValueName))
						postMixChildGuid = RegistryHelper::readValue(childApoPath L"\\" + deviceGuid, postMixChildGuidValueName);

					currentInstallState.installPreMix = foundAt[LFX_INDEX] || foundAt[SFX_INDEX];
					currentInstallState.installPostMix = foundAt[GFX_INDEX] || foundAt[MFX_INDEX] || foundAt[EFX_INDEX];

					if (preMixChildGuid == L"")
						currentInstallState.useOriginalAPOPreMix = false;
					if (postMixChildGuid == L"")
						currentInstallState.useOriginalAPOPostMix = false;

					if (foundAt[LFX_INDEX] || foundAt[GFX_INDEX])
						currentInstallState.installMode = INSTALL_LFX_GFX;
					else if (foundAt[EFX_INDEX])
						currentInstallState.installMode = INSTALL_SFX_EFX;
					else if (foundAt[SFX_INDEX] || foundAt[MFX_INDEX])
						currentInstallState.installMode = INSTALL_SFX_MFX;

					if (currentInstallState.installMode != INSTALL_LFX_GFX)
					{
						const wstring childKeyPath = childApoPath L"\\" + deviceGuid;
						bool complete = true;
						for (int index : {SFX_INDEX, MFX_INDEX, EFX_INDEX})
							if (foundAt[index])
								complete = complete && processingModesComplete(keyPath, childKeyPath, allModeValueNames[index - SFX_INDEX], allSavedModeValueNames[index - SFX_INDEX]);
						// Each offload slot must hold our offload class exactly when the
						// driver has its own legacy offload effect there. Test builds of
						// 3.0.7 also used slots without one (which broke a Realtek
						// endpoint with composite effects) or put the regular classes there.
						const bool stageInstalled[] = {foundAt[SFX_INDEX], foundAt[MFX_INDEX] || foundAt[EFX_INDEX]};
						const wchar_t* const offloadSlots[] = {offloadSfxGuidValueName, offloadMfxGuidValueName};
						const GUID* const offloadGuids[] = {&EQUALIZERAPO_OFFLOAD_PRE_MIX_GUID, &EQUALIZERAPO_OFFLOAD_POST_MIX_GUID};
						for (int i = 0; i < 2 && !input; i++)
						{
							wstring value;
							if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", offloadSlots[i]))
								value = RegistryHelper::readValue(keyPath + L"\\FxProperties", offloadSlots[i]);
							const bool wanted = stageInstalled[i] && !driverOffloadEffect(keyPath, childKeyPath, offloadSlots[i]).empty();
							if (wanted)
								complete = complete && _wcsicmp(value.c_str(), RegistryHelper::getGuidString(*offloadGuids[i]).c_str()) == 0;
							else
								complete = complete && !isOwnApoGuid(value);
						}
						streamSlotsOutdated = !complete;

						// The offload instances wrap the offload effects the driver
						// had, saved at install, when the original effects are used.
						auto savedOffload = [&](const wchar_t* slot) {
							if (!RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, slot))
								return wstring();
							const wstring original = RegistryHelper::readValue(childApoPath L"\\" + deviceGuid, slot);
							return isOwnApoGuid(original) ? wstring() : original;
						};
						if (currentInstallState.useOriginalAPOPreMix)
							offloadPreMixChildGuid = savedOffload(offloadSfxGuidValueName);
						if (currentInstallState.useOriginalAPOPostMix)
							offloadPostMixChildGuid = savedOffload(offloadMfxGuidValueName);
					}

					if (RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, allowSilentBufferValueName))
						currentInstallState.allowSilentBufferModification = RegistryHelper::readValue(childApoPath L"\\" + deviceGuid, allowSilentBufferValueName) != L"false";
					if (RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, disableAutoAdjustValueName))
						currentInstallState.autoAdjust = RegistryHelper::readValue(childApoPath L"\\" + deviceGuid, disableAutoAdjustValueName) == L"false";
				}
				else
				{
					if (RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, lfxGuidValueName))
					{
						preMixChildGuid = originalApoGuids[0];
						postMixChildGuid = originalApoGuids[1];
					}
					else
					{
						preMixChildGuid = originalApoGuids[2];
						postMixChildGuid = originalApoGuids[3];
					}
				}
			}
			else if (RegistryHelper::keyExists(childApoPath) && RegistryHelper::valueExists(childApoPath, deviceGuid))
			{
				for (int i = 0; i < allGuidValueNameCount; i++)
				{
					if (foundAt[i])
					{
						originalApoGuids[i] = RegistryHelper::readValue(childApoPath, deviceGuid);
						if (i == LFX_INDEX || i == SFX_INDEX)
							preMixChildGuid = originalApoGuids[i];
						else
							postMixChildGuid = originalApoGuids[i];
						break;
					}
				}
			}
		}
		else
		{
			if (RegistryHelper::isWindowsVersionAtLeast(6, 3)) // Windows 8.1
			{
				// only use LFX/GFX if the audio driver supplied only those APOs
				if (RegistryHelper::keyExists(keyPath + L"\\FxProperties")
					&& (RegistryHelper::valueExists(keyPath + L"\\FxProperties", lfxGuidValueName) || RegistryHelper::valueExists(keyPath + L"\\FxProperties", gfxGuidValueName))
					&& !RegistryHelper::valueExists(keyPath + L"\\FxProperties", sfxGuidValueName)
					&& !RegistryHelper::valueExists(keyPath + L"\\FxProperties", mfxGuidValueName)
					&& !RegistryHelper::valueExists(keyPath + L"\\FxProperties", efxGuidValueName)
					&& !RegistryHelper::valueExists(keyPath + L"\\FxProperties", multiSfxGuidValueName)
					&& !RegistryHelper::valueExists(keyPath + L"\\FxProperties", multiMfxGuidValueName)
					&& !RegistryHelper::valueExists(keyPath + L"\\FxProperties", multiEfxGuidValueName))
					currentInstallState.installMode = INSTALL_LFX_GFX;
				// bluetooth devices may be combined in Windows 11, EFX will not work then
				else if (RegistryHelper::valueExists(keyPath + L"\\Properties", combinedDeviceValueName))
					currentInstallState.installMode = INSTALL_SFX_MFX;
				else
					currentInstallState.installMode = INSTALL_SFX_EFX;
			}
		}
	}

	return true;
}

bool DeviceAPOInfo::canBeUpgraded() const
{
	return installed && (version != installVersion || streamSlotsOutdated);
}

bool DeviceAPOInfo::hasChanges() const
{
	return installed && selectedInstallState != currentInstallState;
}

bool DeviceAPOInfo::isExperimental() const
{
	return !installed && originalApoGuids[0] == APOGUID_NOKEY;
}

wstring DeviceAPOInfo::getOriginalAPOPreMix()
{
	wstring guid;
	switch (selectedInstallState.installMode)
	{
	case INSTALL_LFX_GFX:
		guid = originalApoGuids[LFX_INDEX];
		if (RegistryHelper::isWindowsVersionAtLeast(6, 3)) // Windows 8.1
		{
			if (originalApoGuids[LFX_INDEX] == APOGUID_NOVALUE && originalApoGuids[GFX_INDEX] == APOGUID_NOVALUE)
				guid = originalApoGuids[SFX_INDEX];
		}
		break;
	case INSTALL_SFX_MFX:
		guid = originalApoGuids[SFX_INDEX];
		if (originalApoGuids[SFX_INDEX] == APOGUID_NOVALUE && originalApoGuids[MFX_INDEX] == APOGUID_NOVALUE)
			guid = originalApoGuids[LFX_INDEX];
		break;
	case INSTALL_SFX_EFX:
		guid = originalApoGuids[SFX_INDEX];
		if (originalApoGuids[SFX_INDEX] == APOGUID_NOVALUE && originalApoGuids[EFX_INDEX] == APOGUID_NOVALUE)
			guid = originalApoGuids[LFX_INDEX];
		break;
	}

	if (guid == APOGUID_NOKEY || guid == APOGUID_NOVALUE)
		guid = L"";

	return guid;
}

wstring DeviceAPOInfo::getOriginalAPOPostMix()
{
	wstring guid;
	switch (selectedInstallState.installMode)
	{
	case INSTALL_LFX_GFX:
		guid = originalApoGuids[GFX_INDEX];
		if (RegistryHelper::isWindowsVersionAtLeast(6, 3)) // Windows 8.1
		{
			if (originalApoGuids[LFX_INDEX] == APOGUID_NOVALUE && originalApoGuids[GFX_INDEX] == APOGUID_NOVALUE)
				guid = originalApoGuids[MFX_INDEX];
		}
		break;
	case INSTALL_SFX_MFX:
		guid = originalApoGuids[MFX_INDEX];
		if (originalApoGuids[SFX_INDEX] == APOGUID_NOVALUE && originalApoGuids[MFX_INDEX] == APOGUID_NOVALUE)
			guid = originalApoGuids[GFX_INDEX];
		break;
	case INSTALL_SFX_EFX:
		guid = originalApoGuids[EFX_INDEX];
		if (originalApoGuids[SFX_INDEX] == APOGUID_NOVALUE && originalApoGuids[EFX_INDEX] == APOGUID_NOVALUE)
			guid = originalApoGuids[GFX_INDEX];
		break;
	}

	if (guid == APOGUID_NOKEY || guid == APOGUID_NOVALUE)
		guid = L"";

	return guid;
}

void DeviceAPOInfo::install()
{
	if (!selectedInstallState.installPreMix && !selectedInstallState.installPostMix)
		return;

	RegistryHelper::createKey(childApoPath);
	RegistryHelper::createKey(childApoPath L"\\" + deviceGuid);

	wstring keyPath;
	if (!input)
		keyPath = renderKeyPath L"\\" + deviceGuid;
	else
		keyPath = captureKeyPath L"\\" + deviceGuid;

	if (!RegistryHelper::keyExists(keyPath + L"\\FxProperties"))
	{
		try
		{
			RegistryHelper::createKey(keyPath + L"\\FxProperties");
		}
		catch (RegistryException e)
		{
			// Permissions were not sufficient, so change them
			RegistryHelper::takeOwnership(keyPath);
			RegistryHelper::makeWritable(keyPath);

			RegistryHelper::createKey(keyPath + L"\\FxProperties");
		}

		RegistryHelper::writeValue(keyPath + L"\\FxProperties", fxTitleValueName, L"Equalizer APO");

		for (int i = 0; i < allGuidValueNameCount; i++)
		{
			RegistryHelper::writeValue(childApoPath L"\\" + deviceGuid, allGuidValueNames[i], APOGUID_NOKEY);
		}
	}
	else
	{
		vector<wstring> valuenames;

		for (int i = 0; i < allGuidValueNameCount; i++)
		{
			wstring apoGuidString = APOGUID_NOVALUE;
			if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", allGuidValueNames[i]))
			{
				apoGuidString = RegistryHelper::readValue(keyPath + L"\\FxProperties", allGuidValueNames[i]);
				// Our own GUID must never be recorded as the original, otherwise
				// a reinstall would restore it into a second slot and apply the
				// effect twice.
				if (isOwnApoGuid(apoGuidString))
					apoGuidString = APOGUID_NOVALUE;
				valuenames.push_back(allGuidValueNames[i]);
			}

			RegistryHelper::writeValue(childApoPath L"\\" + deviceGuid, allGuidValueNames[i], apoGuidString);
		}

		if (!valuenames.empty())
			RegistryHelper::saveToFile(keyPath + L"\\FxProperties", valuenames,
				L"backup_" + StringHelper::replaceIllegalCharacters(deviceName) + L"_" + StringHelper::replaceIllegalCharacters(connectionName) + L".reg");
	}

	wstring preMixValue;
	wstring postMixValue;
	if (selectedInstallState.useOriginalAPOPreMix)
		preMixValue = getOriginalAPOPreMix();
	if (selectedInstallState.useOriginalAPOPostMix)
		postMixValue = getOriginalAPOPostMix();
	RegistryHelper::writeValue(childApoPath L"\\" + deviceGuid, preMixChildGuidValueName, preMixValue);
	RegistryHelper::writeValue(childApoPath L"\\" + deviceGuid, postMixChildGuidValueName, postMixValue);

	RegistryHelper::writeValue(childApoPath L"\\" + deviceGuid, allowSilentBufferValueName, selectedInstallState.allowSilentBufferModification ? L"true" : L"false");
	if (selectedInstallState.autoAdjust)
	{
		if (RegistryHelper::valueExists(childApoPath L"\\" + deviceGuid, disableAutoAdjustValueName))
			RegistryHelper::deleteValue(childApoPath L"\\" + deviceGuid, disableAutoAdjustValueName);
	}
	else
	{
		RegistryHelper::writeValue(childApoPath L"\\" + deviceGuid, disableAutoAdjustValueName, L"true");
	}
	RegistryHelper::writeValue(childApoPath L"\\" + deviceGuid, versionValueName, installVersion);

	if (selectedInstallState.installMode == INSTALL_LFX_GFX)
	{
		if (selectedInstallState.installPreMix)
			RegistryHelper::writeValue(keyPath + L"\\FxProperties", lfxGuidValueName, RegistryHelper::getGuidString(EQUALIZERAPO_PRE_MIX_GUID));
		if (selectedInstallState.installPostMix && !input)
			RegistryHelper::writeValue(keyPath + L"\\FxProperties", gfxGuidValueName, RegistryHelper::getGuidString(EQUALIZERAPO_POST_MIX_GUID));
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", sfxGuidValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", sfxGuidValueName);
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", mfxGuidValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", mfxGuidValueName);
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", efxGuidValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", efxGuidValueName);
	}
	else if (selectedInstallState.installMode == INSTALL_SFX_MFX)
	{
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", lfxGuidValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", lfxGuidValueName);
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", gfxGuidValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", gfxGuidValueName);
		if (selectedInstallState.installPreMix)
		{
			RegistryHelper::writeValue(keyPath + L"\\FxProperties", sfxGuidValueName, RegistryHelper::getGuidString(EQUALIZERAPO_PRE_MIX_GUID));
			mergeProcessingMode(keyPath, childApoPath L"\\" + deviceGuid, sfxProcessingModesValueName, savedSfxModesValueName);
		}
		if (selectedInstallState.installPostMix && !input)
		{
			RegistryHelper::writeValue(keyPath + L"\\FxProperties", mfxGuidValueName, RegistryHelper::getGuidString(EQUALIZERAPO_POST_MIX_GUID));
			mergeProcessingMode(keyPath, childApoPath L"\\" + deviceGuid, mfxProcessingModesValueName, savedMfxModesValueName);
		}
		// Only a foreign EFX stays; our own leftover slot would double-apply.
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", efxGuidValueName))
		{
			wstring efx = RegistryHelper::readValue(keyPath + L"\\FxProperties", efxGuidValueName);
			if (isOwnApoGuid(efx))
				RegistryHelper::deleteValue(keyPath + L"\\FxProperties", efxGuidValueName);
		}
	}
	else if (selectedInstallState.installMode == INSTALL_SFX_EFX)
	{
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", lfxGuidValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", lfxGuidValueName);
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", gfxGuidValueName))
			RegistryHelper::deleteValue(keyPath + L"\\FxProperties", gfxGuidValueName);
		if (selectedInstallState.installPreMix)
		{
			RegistryHelper::writeValue(keyPath + L"\\FxProperties", sfxGuidValueName, RegistryHelper::getGuidString(EQUALIZERAPO_PRE_MIX_GUID));
			mergeProcessingMode(keyPath, childApoPath L"\\" + deviceGuid, sfxProcessingModesValueName, savedSfxModesValueName);
		}
		// Only a foreign MFX stays; our own leftover slot would double-apply.
		if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", mfxGuidValueName))
		{
			wstring mfx = RegistryHelper::readValue(keyPath + L"\\FxProperties", mfxGuidValueName);
			if (isOwnApoGuid(mfx))
				RegistryHelper::deleteValue(keyPath + L"\\FxProperties", mfxGuidValueName);
		}
		if (selectedInstallState.installPostMix && !input)
		{
			RegistryHelper::writeValue(keyPath + L"\\FxProperties", efxGuidValueName, RegistryHelper::getGuidString(EQUALIZERAPO_POST_MIX_GUID));
			mergeProcessingMode(keyPath, childApoPath L"\\" + deviceGuid, efxProcessingModesValueName, savedEfxModesValueName);
		}
	}

	wstring childKeyPath = childApoPath L"\\" + deviceGuid;
	// A mode list we merged into earlier goes back to the driver's own once
	// Equalizer APO no longer sits in that slot (for example after switching
	// from SFX/MFX to SFX/EFX or to LFX/GFX).
	const wchar_t* const streamSlots[] = {sfxGuidValueName, mfxGuidValueName, efxGuidValueName};
	for (int i = 0; i < 3; i++)
	{
		const bool ours = RegistryHelper::valueExists(keyPath + L"\\FxProperties", streamSlots[i])
			&& isOwnApoGuid(RegistryHelper::readValue(keyPath + L"\\FxProperties", streamSlots[i]));
		if (!ours)
			restoreProcessingMode(keyPath, childKeyPath, allModeValueNames[i], allSavedModeValueNames[i]);
	}
	if (selectedInstallState.installMode == INSTALL_LFX_GFX || input)
	{
		restoreOffloadSlot(keyPath, childKeyPath, offloadSfxGuidValueName);
		restoreOffloadSlot(keyPath, childKeyPath, offloadMfxGuidValueName);
		restoreProcessingMode(keyPath, childKeyPath, offloadSfxProcessingModesValueName, savedOffloadSfxModesValueName);
		restoreProcessingMode(keyPath, childKeyPath, offloadMfxProcessingModesValueName, savedOffloadMfxModesValueName);
	}
	else
	{
		// Offloaded streams skip SFX/MFX/EFX: they get the same two stages from
		// the offload slots (stream effect = pre-mix, mode effect = post-mix,
		// since an offloaded stream is mixed in hardware after its mode effect).
		// Only slots where the driver has its own legacy offload effect are used;
		// anything an earlier version put elsewhere is taken back out.
		auto offloadSlot = [&](bool stageInstalled, const wchar_t* slot, const wchar_t* modes, const wchar_t* savedModes, const GUID& apoGuid) {
			if (stageInstalled && !driverOffloadEffect(keyPath, childKeyPath, slot).empty())
			{
				installOffloadSlot(keyPath, childKeyPath, slot, apoGuid);
				mergeProcessingMode(keyPath, childKeyPath, modes, savedModes);
			}
			else
			{
				restoreOffloadSlot(keyPath, childKeyPath, slot);
				restoreProcessingMode(keyPath, childKeyPath, modes, savedModes);
			}
		};
		offloadSlot(selectedInstallState.installPreMix, offloadSfxGuidValueName, offloadSfxProcessingModesValueName, savedOffloadSfxModesValueName, EQUALIZERAPO_OFFLOAD_PRE_MIX_GUID);
		offloadSlot(selectedInstallState.installPostMix, offloadMfxGuidValueName, offloadMfxProcessingModesValueName, savedOffloadMfxModesValueName, EQUALIZERAPO_OFFLOAD_POST_MIX_GUID);
	}

	// force-enable enhancements
	if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", disableEnhancementsValueName))
		RegistryHelper::deleteValue(keyPath + L"\\FxProperties", disableEnhancementsValueName);
}

void DeviceAPOInfo::uninstall()
{
	wstring keyPath;
	if (!input)
		keyPath = renderKeyPath L"\\" + deviceGuid;
	else
		keyPath = captureKeyPath L"\\" + deviceGuid;

	if (originalApoGuids[0] == APOGUID_NOKEY)
	{
		RegistryHelper::deleteKey(keyPath + L"\\FxProperties");
	}
	else
	{
		for (int i = 0; i < allGuidValueNameCount; i++)
		{
			if (originalApoGuids[i] == APOGUID_NOVALUE)
			{
				if (RegistryHelper::valueExists(keyPath + L"\\FxProperties", allGuidValueNames[i]))
					RegistryHelper::deleteValue(keyPath + L"\\FxProperties", allGuidValueNames[i]);
			}
			else if (originalApoGuids[i] != L"")
			{
				RegistryHelper::writeValue(keyPath + L"\\FxProperties", allGuidValueNames[i], originalApoGuids[i]);
			}
		}

		// Put the driver's own processing-mode lists back before the child key
		// that remembers them is removed.
		wstring childKeyPath = childApoPath L"\\" + deviceGuid;
		restoreProcessingMode(keyPath, childKeyPath, sfxProcessingModesValueName, savedSfxModesValueName);
		restoreProcessingMode(keyPath, childKeyPath, mfxProcessingModesValueName, savedMfxModesValueName);
		restoreProcessingMode(keyPath, childKeyPath, efxProcessingModesValueName, savedEfxModesValueName);
		restoreProcessingMode(keyPath, childKeyPath, offloadSfxProcessingModesValueName, savedOffloadSfxModesValueName);
		restoreProcessingMode(keyPath, childKeyPath, offloadMfxProcessingModesValueName, savedOffloadMfxModesValueName);
		restoreOffloadSlot(keyPath, childKeyPath, offloadSfxGuidValueName);
		restoreOffloadSlot(keyPath, childKeyPath, offloadMfxGuidValueName);
	}

	if (RegistryHelper::keyExists(childApoPath) && RegistryHelper::valueExists(childApoPath, deviceGuid))
		RegistryHelper::deleteValue(childApoPath, deviceGuid);

	if (RegistryHelper::keyExists(childApoPath L"\\" + deviceGuid))
		RegistryHelper::deleteKey(childApoPath L"\\" + deviceGuid);

	if (RegistryHelper::keyExists(childApoPath) && RegistryHelper::keyEmpty(childApoPath))
		RegistryHelper::deleteKey(childApoPath);
}

void DeviceAPOInfo::reinstall()
{
	uninstall();
	load(deviceGuid);
	install();
}

wstring DeviceAPOInfo::getConnectionName() const
{
	return connectionName;
}

wstring DeviceAPOInfo::getDeviceName() const
{
	return deviceName;
}

wstring DeviceAPOInfo::getDeviceGuid() const
{
	return deviceGuid;
}

wstring DeviceAPOInfo::getDeviceString() const
{
	return getConnectionName() + L" " + getDeviceName() + L" " + getDeviceGuid();
}

unsigned DeviceAPOInfo::getChannelCount() const
{
	return channelCount;
}

unsigned DeviceAPOInfo::getSampleRate() const
{
	return sampleRate;
}

unsigned long DeviceAPOInfo::getChannelMask() const
{
	return channelMask;
}

bool DeviceAPOInfo::isInput() const
{
	return input;
}

bool DeviceAPOInfo::isInstalled() const
{
	return installed;
}

bool DeviceAPOInfo::isEnhancementsDisabled() const
{
	return enhancementsDisabled;
}

bool DeviceAPOInfo::isDefaultDevice() const
{
	return defaultDevice;
}

bool DeviceAPOInfo::isDisabled() const
{
	return disabled;
}

bool DeviceAPOInfo::isUnplugged() const
{
	return unplugged;
}

const DeviceAPOInfo::InstallState& DeviceAPOInfo::getCurrentInstallState()
{
	return currentInstallState;
}

DeviceAPOInfo::InstallState& DeviceAPOInfo::getSelectedInstallState()
{
	return selectedInstallState;
}

wstring DeviceAPOInfo::getPreMixChildGuid()
{
	return preMixChildGuid;
}

wstring DeviceAPOInfo::getPostMixChildGuid()
{
	return postMixChildGuid;
}

wstring DeviceAPOInfo::getOffloadPreMixChildGuid()
{
	return offloadPreMixChildGuid;
}

wstring DeviceAPOInfo::getOffloadPostMixChildGuid()
{
	return offloadPostMixChildGuid;
}

void DeviceAPOInfo::testAPOInstallation()
{
	IMMDeviceEnumerator* enumerator = NULL;
	IMMDevice* device = NULL;
	IAudioClient* audioClient = NULL;
	WAVEFORMATEX* format = NULL;

	HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), NULL, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&enumerator);
	if (FAILED(hr))
		fail(L"CoCreateInstance for IMMDeviceEnumerator", hr);
	SCOPE_EXIT{enumerator->Release(); };

	hr = enumerator->GetDevice(((input ? L"{0.0.1.00000000}." : L"{0.0.0.00000000}.") + deviceGuid).c_str(), &device);
	if (FAILED(hr))
		fail(L"GetDevice", hr);
	SCOPE_EXIT{device->Release(); };

	DWORD state;
	hr = device->GetState(&state);
	if (FAILED(hr))
		fail(L"GetState", hr);
	if (state & DEVICE_STATE_DISABLED || state & DEVICE_STATE_UNPLUGGED)
		return;

	hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, NULL, (void**)&audioClient);
	if (FAILED(hr))
		fail(L"Activate", hr);
	SCOPE_EXIT{audioClient->Release(); };

	hr = audioClient->GetMixFormat(&format);
	if (FAILED(hr))
		fail(L"GetMixFormat", hr);
	SCOPE_EXIT{CoTaskMemFree(format); };

	hr = audioClient->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, 1000000 /*100 ms*/, 0, format, NULL);
	if (FAILED(hr))
		fail(L"Initialize", hr);
}

void DeviceAPOInfo::fail(const wstring& functionName, HRESULT hr)
{
	_com_error err(hr);
	const wchar_t* msg = err.ErrorMessage();
	throw DeviceException(functionName + L" failed for device \"" + deviceName + L"\" (" + msg + L")");
}
