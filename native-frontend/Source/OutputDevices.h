#pragma once
#include <juce_core/juce_core.h>
#if JUCE_WINDOWS
#include <windows.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>
#endif
namespace syzygy {
// Read-only endpoint enumeration. No device is activated/opened here.
inline juce::StringArray outputDevices(){juce::StringArray names;
   #if JUCE_WINDOWS
    const auto initialized=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    IMMDeviceEnumerator* enumerator=nullptr;IMMDeviceCollection* devices=nullptr;
    if(SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,__uuidof(IMMDeviceEnumerator),reinterpret_cast<void**>(&enumerator)))){
        if(SUCCEEDED(enumerator->EnumAudioEndpoints(eRender,DEVICE_STATE_ACTIVE,&devices))){UINT count=0;devices->GetCount(&count);
            for(UINT i=0;i<count;++i){IMMDevice* device=nullptr;IPropertyStore* properties=nullptr;
                if(SUCCEEDED(devices->Item(i,&device))){if(SUCCEEDED(device->OpenPropertyStore(STGM_READ,&properties))){PROPVARIANT value;PropVariantInit(&value);
                    if(SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName,&value))&&value.vt==VT_LPWSTR)names.addIfNotAlreadyThere(juce::String(value.pwszVal));
                    PropVariantClear(&value);properties->Release();}device->Release();}}
            devices->Release();}enumerator->Release();}
    if(SUCCEEDED(initialized))CoUninitialize();
   #endif
    return names;
}
}
