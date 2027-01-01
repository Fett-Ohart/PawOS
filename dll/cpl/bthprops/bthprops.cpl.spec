@ stub BluetoothAddressToString
@ stdcall -import BluetoothAuthenticateDevice(ptr ptr ptr wstr long)
@ stdcall -import BluetoothAuthenticateDeviceEx(ptr ptr ptr ptr long)
@ stdcall -import BluetoothAuthenticateMultipleDevices(ptr ptr long ptr)
@ stub BluetoothAuthenticationAgent
@ stdcall -import BluetoothDisconnectDevice(ptr ptr)
@ stdcall -import BluetoothDisplayDeviceProperties(ptr ptr)
@ stdcall -import BluetoothEnableDiscovery(ptr long)
@ stdcall -import BluetoothEnableIncomingConnections(ptr long)
@ stdcall -import BluetoothEnumerateInstalledServices(ptr ptr ptr ptr)
@ stdcall -import BluetoothEnumerateInstalledServicesEx(ptr ptr ptr ptr long)
@ stub BluetoothFindBrowseGroupClose
@ stub BluetoothFindClassIdClose
@ stdcall -import BluetoothFindDeviceClose(ptr)
@ stub BluetoothFindFirstBrowseGroup
@ stub BluetoothFindFirstClassId
@ stdcall -import BluetoothFindFirstDevice(ptr ptr)
@ stub BluetoothFindFirstProfileDescriptor
@ stub BluetoothFindFirstProtocolDescriptorStack
@ stub BluetoothFindFirstProtocolEntry
@ stdcall -import BluetoothFindFirstRadio(ptr ptr)
@ stub BluetoothFindFirstService
@ stub BluetoothFindFirstServiceEx
@ stub BluetoothFindNextBrowseGroup
@ stub BluetoothFindNextClassId
@ stdcall -import BluetoothFindNextDevice(ptr ptr)
@ stub BluetoothFindNextProfileDescriptor
@ stub BluetoothFindNextProtocolDescriptorStack
@ stub BluetoothFindNextProtocolEntry
@ stdcall -import BluetoothFindNextRadio(ptr ptr)
@ stub BluetoothFindNextService
@ stub BluetoothFindProfileDescriptorClose
@ stub BluetoothFindProtocolDescriptorStackClose
@ stub BluetoothFindProtocolEntryClose
@ stdcall -import BluetoothFindRadioClose(ptr)
@ stub BluetoothFindServiceClose
@ stdcall -import BluetoothGetDeviceInfo(ptr ptr)
@ stdcall -import BluetoothGetRadioInfo(ptr ptr)
@ stdcall -import BluetoothIsConnectable(ptr)
@ stdcall -import BluetoothIsDiscoverable(ptr)
@ stdcall -import BluetoothIsVersionAvailable(long long)
@ stub BluetoothMapClassOfDeviceToImageIndex
@ stub BluetoothMapClassOfDeviceToString
@ stdcall -import BluetoothRegisterForAuthentication(ptr ptr ptr ptr)
@ stdcall -import BluetoothRegisterForAuthenticationEx(ptr ptr ptr ptr)
@ stdcall -import BluetoothRemoveDevice(ptr)
@ stdcall -import BluetoothSdpEnumAttributes(ptr long ptr ptr)
@ stdcall -import BluetoothSdpGetAttributeValue(ptr long long ptr)
@ stdcall -import BluetoothSdpGetContainerElementData(ptr long ptr ptr)
@ stdcall -import BluetoothSdpGetElementData(ptr long ptr)
@ stdcall -import BluetoothSdpGetString(ptr long ptr long ptr ptr)
@ stdcall -import BluetoothSelectDevices(ptr)
@ stdcall -import BluetoothSelectDevicesFree(ptr)
@ stdcall -import BluetoothSendAuthenticationResponse(ptr ptr wstr)
@ stdcall -import BluetoothSendAuthenticationResponseEx(ptr ptr)
@ stub BluetoothSetLocalServiceInfo
@ stdcall -import BluetoothSetServiceState(ptr ptr ptr long)
@ stdcall -import BluetoothUnregisterAuthentication(ptr)
@ stdcall -import BluetoothUpdateDeviceRecord(ptr)
@ stub BthpEnableAllServices
@ stub BthpFindPnpInfo
@ stub BthpMapStatusToErr
@ stdcall CPlApplet(ptr long ptr ptr)
@ stdcall -private DllCanUnloadNow()
@ stub DllGetClassObject
