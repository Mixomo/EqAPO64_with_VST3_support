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
#include <string>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "EqualizerAPO.h"
#include "ClassFactory.h"
#include "../helpers/RegistryHelper.h"
#include "../helpers/LogHelper.h"

using namespace std;

static HINSTANCE hModule;

BOOL WINAPI DllMain(HINSTANCE hModule, DWORD dwReason, void* lpReserved)
{
	if (dwReason == DLL_PROCESS_ATTACH)
		::hModule = hModule;

	return TRUE;
}

STDAPI DllCanUnloadNow()
{
	if (EqualizerAPO::instCount == 0 && ClassFactory::lockCount == 0)
		return S_OK;
	else
		return S_FALSE;
}

static const wstring clsidRoot = L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Classes\\CLSID\\";

// Every class this DLL serves: the two stages, in the regular and offload slots.
struct ApoClass {const CRegAPOProperties<1>* properties;const wchar_t* name;};
static const ApoClass apoClasses[] = {
	{&EqualizerAPO::regPostMixProperties, L"EqualizerAPO Post-Mix Class"},
	{&EqualizerAPO::regPreMixProperties, L"EqualizerAPO Pre-Mix Class"},
	{&EqualizerAPO::regOffloadPostMixProperties, L"EqualizerAPO Offload Post-Mix Class"},
	{&EqualizerAPO::regOffloadPreMixProperties, L"EqualizerAPO Offload Pre-Mix Class"},
};

STDAPI DllGetClassObject(const CLSID& clsid, const IID& iid, void** ppv)
{
	bool known = false;
	for (const ApoClass& apoClass : apoClasses)
		known = known || clsid == apoClass.properties->m_Properties.clsid;
	if (!known)
		return CLASS_E_CLASSNOTAVAILABLE;

	ClassFactory* factory = new ClassFactory();
	if (factory == NULL)
		return E_OUTOFMEMORY;

	HRESULT hr = factory->QueryInterface(iid, ppv);
	factory->Release();

	return hr;
}

static void unregisterAll()
{
	for (const ApoClass& apoClass : apoClasses)
		UnregisterAPO(apoClass.properties->m_Properties.clsid);
}

STDAPI DllRegisterServer()
{
	wchar_t filename[1024];
	GetModuleFileNameW(hModule, filename, sizeof(filename) / sizeof(wchar_t));

	for (const ApoClass& apoClass : apoClasses)
	{
		HRESULT hr = RegisterAPO(*apoClass.properties);
		if (FAILED(hr))
		{
			unregisterAll();
			return hr;
		}
	}

	try
	{
		for (const ApoClass& apoClass : apoClasses)
		{
			wstring apoClsidString = RegistryHelper::getGuidString(apoClass.properties->m_Properties.clsid);

			RegistryHelper::createKey(clsidRoot + apoClsidString);
			RegistryHelper::writeValue(clsidRoot + apoClsidString, L"", apoClass.name);
			RegistryHelper::createKey(clsidRoot + apoClsidString + L"\\InprocServer32");
			RegistryHelper::writeValue(clsidRoot + apoClsidString + L"\\InprocServer32", L"", filename);
			RegistryHelper::writeValue(clsidRoot + apoClsidString + L"\\InprocServer32", L"ThreadingModel", L"Both");
		}
	}
	catch (RegistryException e)
	{
		unregisterAll();
		return E_FAIL;
	}

	return S_OK;
}

STDAPI DllUnregisterServer()
{
	try
	{
		for (const ApoClass& apoClass : apoClasses)
		{
			wstring apoClsidString = RegistryHelper::getGuidString(apoClass.properties->m_Properties.clsid);
			if (!RegistryHelper::keyExists(clsidRoot + apoClsidString))
				continue;
			RegistryHelper::deleteKey(clsidRoot + apoClsidString + L"\\InprocServer32");
			RegistryHelper::deleteKey(clsidRoot + apoClsidString);
		}
	}
	catch (RegistryException e)
	{
		return E_FAIL;
	}

	HRESULT hr = UnregisterAPO(EQUALIZERAPO_POST_MIX_GUID);
	UnregisterAPO(EQUALIZERAPO_PRE_MIX_GUID);
	UnregisterAPO(EQUALIZERAPO_OFFLOAD_POST_MIX_GUID);
	UnregisterAPO(EQUALIZERAPO_OFFLOAD_PRE_MIX_GUID);

	return hr;
}
