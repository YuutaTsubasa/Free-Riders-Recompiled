# Import inventory

Function imports: 299 (measured).
Implemented bindings: 112 (108 measured + 4 XMA stage A stubs; see `src/guest_xma.h`).
The rest log once and stop explicitly with their name and call site.
Verified unavailable services have explicit bindings; unknown signatures do not invent outputs.
Terminal imports stop the host with a BOOT line.

| Module | Ordinal | Guest thunk | Import | Binding |
|---|---|---|---|---|
| xam.xex | 977 | 0x82ACB23C | __imp__XGetVideoMode | implemented |
| xam.xex | 972 | 0x82ACB24C | __imp__XGetGameRegion | implemented |
| xam.xex | 651 | 0x82ACB25C | __imp__XNotifyGetNext | implemented |
| xam.xex | 652 | 0x82ACB26C | __imp__XNotifyPositionUI | implemented |
| xam.xex | 601 | 0x82ACB27C | __imp__XamContentCreateEx | implemented |
| xam.xex | 602 | 0x82ACB28C | __imp__XamContentClose | implemented |
| xam.xex | 610 | 0x82ACB29C | __imp__XamContentGetCreator | implemented |
| xam.xex | 604 | 0x82ACB2AC | __imp__XamContentCreateEnumerator | unimplemented |
| xam.xex | 605 | 0x82ACB2BC | __imp__XamContentCreateDeviceEnumerator | unimplemented |
| xam.xex | 613 | 0x82ACB2CC | __imp__XamContentGetDeviceState | implemented |
| xam.xex | 606 | 0x82ACB2DC | __imp__XamContentGetDeviceData | unimplemented |
| xam.xex | 503 | 0x82ACB2EC | __imp__XMsgStartIORequest | implemented |
| xam.xex | 504 | 0x82ACB2FC | __imp__XMsgCancelIORequest | unimplemented |
| xam.xex | 592 | 0x82ACB30C | __imp__XamEnumerate | unimplemented |
| xam.xex | 526 | 0x82ACB31C | __imp__XamUserGetName | implemented |
| xam.xex | 528 | 0x82ACB32C | __imp__XamUserGetSigninState | implemented |
| xam.xex | 531 | 0x82ACB33C | __imp__XamUserAreUsersFriends | unimplemented |
| xam.xex | 530 | 0x82ACB34C | __imp__XamUserCheckPrivilege | implemented |
| xam.xex | 642 | 0x82ACB35C | __imp__XamGetSystemVersion | implemented |
| xam.xex | 759 | 0x82ACB36C | __imp__XamUserCreateStatsEnumerator | unimplemented |
| xam.xex | 522 | 0x82ACB37C | __imp__XamUserGetXUID | implemented |
| xam.xex | 854 | 0x82ACB38C | __imp__XamShowNuiGuideUI | implemented |
| xam.xex | 1146 | 0x82ACB39C | __imp__XamShowNuiSigninUI | implemented |
| xam.xex | 1147 | 0x82ACB3AC | __imp__XamShowNuiControllerRequiredUI | implemented |
| xam.xex | 1138 | 0x82ACB3BC | __imp__XamShowNuiFriendsUI | implemented |
| xam.xex | 1140 | 0x82ACB3CC | __imp__XamShowNuiGamerCardUIForXUID | implemented |
| xam.xex | 1144 | 0x82ACB3DC | __imp__XamShowNuiPartyUI | implemented |
| xam.xex | 1136 | 0x82ACB3EC | __imp__XamShowNuiDeviceSelectorUI | implemented |
| xam.xex | 1143 | 0x82ACB3FC | __imp__XamShowNuiMessageBoxUI | implemented |
| xam.xex | 650 | 0x82ACB40C | __imp__XamNotifyCreateListener | implemented |
| xam.xex | 502 | 0x82ACB41C | __imp__XMsgSystemProcessCall | unimplemented |
| xam.xex | 500 | 0x82ACB42C | __imp__XMsgInProcessCall | implemented |
| xam.xex | 2181 | 0x82ACB43C | __imp__XamNuiGetDeviceStatus | implemented |
| xam.xex | 732 | 0x82ACB44C | __imp__XamShowMessageBoxUIEx | implemented |
| xam.xex | 973 | 0x82ACB45C | __imp__XGetLanguage | unimplemented |
| xam.xex | 971 | 0x82ACB46C | __imp__XGetAVPack | unimplemented |
| xam.xex | 425 | 0x82ACB47C | __imp__XamLoaderTerminateTitle | implemented |
| xam.xex | 640 | 0x82ACB48C | __imp__XamGetExecutionId | unimplemented |
| xboxkrnl.exe | 302 | 0x82ACB49C | __imp__RtlInitializeCriticalSection | implemented |
| xboxkrnl.exe | 293 | 0x82ACB4AC | __imp__RtlEnterCriticalSection | implemented |
| xboxkrnl.exe | 304 | 0x82ACB4BC | __imp__RtlLeaveCriticalSection | implemented |
| xboxkrnl.exe | 261 | 0x82ACB4CC | __imp__ObDereferenceObject | implemented |
| xboxkrnl.exe | 270 | 0x82ACB4DC | __imp__ObOpenObjectByPointer | unimplemented |
| xboxkrnl.exe | 153 | 0x82ACB4EC | __imp__KeSetBasePriorityThread | implemented |
| xboxkrnl.exe | 272 | 0x82ACB4FC | __imp__ObReferenceObjectByHandle | implemented |
| xboxkrnl.exe | 129 | 0x82ACB50C | __imp__KeQueryBasePriorityThread | implemented |
| xboxkrnl.exe | 252 | 0x82ACB51C | __imp__NtSuspendThread | implemented |
| xboxkrnl.exe | 227 | 0x82ACB52C | __imp__NtQueueApcThread | unimplemented |
| xboxkrnl.exe | 151 | 0x82ACB53C | __imp__KeSetAffinityThread | implemented |
| xboxkrnl.exe | 245 | 0x82ACB54C | __imp__NtResumeThread | implemented |
| xboxkrnl.exe | 209 | 0x82ACB55C | __imp__NtCreateEvent | implemented |
| xboxkrnl.exe | 223 | 0x82ACB56C | __imp__NtOpenFile | unimplemented |
| xboxkrnl.exe | 300 | 0x82ACB57C | __imp__RtlInitAnsiString | implemented |
| xboxkrnl.exe | 210 | 0x82ACB58C | __imp__NtCreateFile | implemented |
| xboxkrnl.exe | 102 | 0x82ACB59C | __imp__KeGetCurrentProcessType | implemented |
| xboxkrnl.exe | 404 | 0x82ACB5AC | __imp__XexCheckExecutablePrivilege | implemented |
| xboxkrnl.exe | 213 | 0x82ACB5BC | __imp__NtCreateSemaphore | implemented |
| xboxkrnl.exe | 243 | 0x82ACB5CC | __imp__NtReleaseSemaphore | implemented |
| xboxkrnl.exe | 254 | 0x82ACB5DC | __imp__NtWaitForMultipleObjectsEx | implemented |
| xboxkrnl.exe | 246 | 0x82ACB5EC | __imp__NtSetEvent | implemented |
| xboxkrnl.exe | 16 | 0x82ACB5FC | __imp__ExGetXConfigSetting | implemented |
| xboxkrnl.exe | 247 | 0x82ACB60C | __imp__NtSetInformationFile | implemented |
| xboxkrnl.exe | 285 | 0x82ACB61C | __imp__RtlCompareStringN | unimplemented |
| xboxkrnl.exe | 207 | 0x82ACB62C | __imp__NtClose | implemented |
| xboxkrnl.exe | 253 | 0x82ACB63C | __imp__NtWaitForSingleObjectEx | implemented |
| xboxkrnl.exe | 255 | 0x82ACB64C | __imp__NtWriteFile | unimplemented |
| xboxkrnl.exe | 239 | 0x82ACB65C | __imp__NtQueryVolumeInformationFile | unimplemented |
| xboxkrnl.exe | 232 | 0x82ACB66C | __imp__NtQueryInformationFile | implemented |
| xboxkrnl.exe | 299 | 0x82ACB67C | __imp__RtlImageXexHeaderField | implemented |
| xboxkrnl.exe | 309 | 0x82ACB68C | __imp__RtlNtStatusToDosError | implemented |
| xboxkrnl.exe | 314 | 0x82ACB69C | __imp___snprintf | implemented |
| xboxkrnl.exe | 231 | 0x82ACB6AC | __imp__NtQueryFullAttributesFile | implemented |
| xboxkrnl.exe | 307 | 0x82ACB6BC | __imp__RtlMultiByteToUnicodeN | implemented |
| xboxkrnl.exe | 206 | 0x82ACB6CC | __imp__NtClearEvent | implemented |
| xboxkrnl.exe | 196 | 0x82ACB6DC | __imp__MmQueryAddressProtect | implemented |
| xboxkrnl.exe | 334 | 0x82ACB6EC | __imp__vsprintf | implemented |
| xboxkrnl.exe | 417 | 0x82ACB6FC | __imp__XexUnloadImage | implemented |
| xboxkrnl.exe | 407 | 0x82ACB70C | __imp__XexGetProcedureAddress | implemented |
| xboxkrnl.exe | 409 | 0x82ACB71C | __imp__XexLoadImage | implemented |
| xboxkrnl.exe | 406 | 0x82ACB72C | __imp__XexGetModuleSection | implemented |
| xboxkrnl.exe | 405 | 0x82ACB73C | __imp__XexGetModuleHandle | implemented |
| xboxkrnl.exe | 323 | 0x82ACB74C | __imp__RtlUnicodeToMultiByteN | unimplemented |
| xboxkrnl.exe | 3 | 0x82ACB75C | __imp__DbgPrint | unimplemented |
| xboxkrnl.exe | 421 | 0x82ACB76C | __imp____C_specific_handler | unimplemented |
| xboxkrnl.exe | 13 | 0x82ACB77C | __imp__ExCreateThread | implemented |
| xboxkrnl.exe | 90 | 0x82ACB78C | __imp__KeDelayExecutionThread | implemented |
| xboxkrnl.exe | 228 | 0x82ACB79C | __imp__NtQueryDirectoryFile | unimplemented |
| xboxkrnl.exe | 241 | 0x82ACB7AC | __imp__NtReadFileScatter | unimplemented |
| xboxkrnl.exe | 240 | 0x82ACB7BC | __imp__NtReadFile | implemented |
| xboxkrnl.exe | 218 | 0x82ACB7CC | __imp__NtDuplicateObject | unimplemented |
| xboxkrnl.exe | 25 | 0x82ACB7DC | __imp__ExTerminateThread | implemented |
| xboxkrnl.exe | 192 | 0x82ACB7EC | __imp__MmLockAndMapSegmentArray | unimplemented |
| xboxkrnl.exe | 201 | 0x82ACB7FC | __imp__MmUnlockAndUnmapSegmentArray | unimplemented |
| xboxkrnl.exe | 65 | 0x82ACB80C | __imp__IoInvalidDeviceRequest | unimplemented |
| xboxkrnl.exe | 271 | 0x82ACB81C | __imp__ObReferenceObject | unimplemented |
| xboxkrnl.exe | 55 | 0x82ACB82C | __imp__IoCreateDevice | unimplemented |
| xboxkrnl.exe | 125 | 0x82ACB83C | __imp__KeLeaveCriticalRegion | implemented |
| xboxkrnl.exe | 57 | 0x82ACB84C | __imp__IoDeleteDevice | unimplemented |
| xboxkrnl.exe | 95 | 0x82ACB85C | __imp__KeEnterCriticalRegion | implemented |
| xboxkrnl.exe | 176 | 0x82ACB86C | __imp__KeWaitForSingleObject | implemented |
| xboxkrnl.exe | 157 | 0x82ACB87C | __imp__KeSetEvent | implemented |
| xboxkrnl.exe | 11 | 0x82ACB88C | __imp__ExAllocatePoolTypeWithTag | unimplemented |
| xboxkrnl.exe | 15 | 0x82ACB89C | __imp__ExFreePool | unimplemented |
| xboxkrnl.exe | 319 | 0x82ACB8AC | __imp__RtlTimeFieldsToTime | unimplemented |
| xboxkrnl.exe | 320 | 0x82ACB8BC | __imp__RtlTimeToTimeFields | unimplemented |
| xboxkrnl.exe | 402 | 0x82ACB8CC | __imp__XeCryptSha | unimplemented |
| xboxkrnl.exe | 53 | 0x82ACB8DC | __imp__IoCompleteRequest | unimplemented |
| xboxkrnl.exe | 180 | 0x82ACB8EC | __imp__KfReleaseSpinLock | unimplemented |
| xboxkrnl.exe | 177 | 0x82ACB8FC | __imp__KfAcquireSpinLock | unimplemented |
| xboxkrnl.exe | 329 | 0x82ACB90C | __imp__RtlUpcaseUnicodeChar | unimplemented |
| xboxkrnl.exe | 265 | 0x82ACB91C | __imp__ObIsTitleObject | unimplemented |
| xboxkrnl.exe | 52 | 0x82ACB92C | __imp__IoCheckShareAccess | unimplemented |
| xboxkrnl.exe | 71 | 0x82ACB93C | __imp__IoSetShareAccess | unimplemented |
| xboxkrnl.exe | 132 | 0x82ACB94C | __imp__KeQuerySystemTime | implemented |
| xboxkrnl.exe | 69 | 0x82ACB95C | __imp__IoRemoveShareAccess | unimplemented |
| xboxkrnl.exe | 602 | 0x82ACB96C | __imp__StfsControlDevice | unimplemented |
| xboxkrnl.exe | 601 | 0x82ACB97C | __imp__StfsCreateDevice | unimplemented |
| xboxkrnl.exe | 220 | 0x82ACB98C | __imp__NtFreeVirtualMemory | implemented |
| xboxkrnl.exe | 204 | 0x82ACB99C | __imp__NtAllocateVirtualMemory | implemented |
| xboxkrnl.exe | 219 | 0x82ACB9AC | __imp__NtFlushBuffersFile | unimplemented |
| xboxkrnl.exe | 259 | 0x82ACB9BC | __imp__ObCreateSymbolicLink | unimplemented |
| xboxkrnl.exe | 260 | 0x82ACB9CC | __imp__ObDeleteSymbolicLink | unimplemented |
| xboxkrnl.exe | 143 | 0x82ACB9DC | __imp__KeResetEvent | implemented |
| xboxkrnl.exe | 21 | 0x82ACB9EC | __imp__ExRegisterTitleTerminateNotification | implemented |
| xboxkrnl.exe | 40 | 0x82ACB9FC | __imp__HalReturnToFirmware | implemented |
| xboxkrnl.exe | 186 | 0x82ACBA0C | __imp__MmAllocatePhysicalMemoryEx | implemented |
| xboxkrnl.exe | 197 | 0x82ACBA1C | __imp__MmQueryAllocationSize | implemented |
| xboxkrnl.exe | 199 | 0x82ACBA2C | __imp__MmSetAddressProtect | unimplemented |
| xboxkrnl.exe | 189 | 0x82ACBA3C | __imp__MmFreePhysicalMemory | implemented |
| xboxkrnl.exe | 294 | 0x82ACBA4C | __imp__RtlFillMemoryUlong | unimplemented |
| xboxkrnl.exe | 83 | 0x82ACBA5C | __imp__KeBugCheckEx | unimplemented |
| xboxkrnl.exe | 283 | 0x82ACBA6C | __imp__RtlCompareMemoryUlong | unimplemented |
| xboxkrnl.exe | 282 | 0x82ACBA7C | __imp__RtlCompareMemory | unimplemented |
| xboxkrnl.exe | 238 | 0x82ACBA8C | __imp__NtQueryVirtualMemory | unimplemented |
| xboxkrnl.exe | 310 | 0x82ACBA9C | __imp__RtlRaiseException | unimplemented |
| xboxkrnl.exe | 131 | 0x82ACBAAC | __imp__KeQueryPerformanceFrequency | implemented |
| xboxkrnl.exe | 455 | 0x82ACBABC | __imp__VdPersistDisplay | unimplemented |
| xboxkrnl.exe | 603 | 0x82ACBACC | __imp__VdSwap | unimplemented |
| xboxkrnl.exe | 445 | 0x82ACBADC | __imp__VdGetSystemCommandBuffer | unimplemented |
| xboxkrnl.exe | 137 | 0x82ACBAEC | __imp__KeReleaseSpinLockFromRaisedIrql | unimplemented |
| xboxkrnl.exe | 77 | 0x82ACBAFC | __imp__KeAcquireSpinLockAtRaisedIrql | unimplemented |
| xboxkrnl.exe | 479 | 0x82ACBB0C | __imp__KiApcNormalRoutineNop | unimplemented |
| xboxkrnl.exe | 438 | 0x82ACBB1C | __imp__VdEnableRingBufferRPtrWriteBack | unimplemented |
| xboxkrnl.exe | 451 | 0x82ACBB2C | __imp__VdInitializeRingBuffer | unimplemented |
| xboxkrnl.exe | 190 | 0x82ACBB3C | __imp__MmGetPhysicalAddress | implemented (XMA stage A stub) |
| xboxkrnl.exe | 473 | 0x82ACBB4C | __imp__VdSetSystemCommandBufferGpuIdentifierAddress | unimplemented |
| xboxkrnl.exe | 441 | 0x82ACBB5C | __imp__VdGetCurrentDisplayGamma | unimplemented |
| xboxkrnl.exe | 315 | 0x82ACBB6C | __imp__sprintf | implemented |
| xboxkrnl.exe | 333 | 0x82ACBB7C | __imp___vsnprintf | implemented |
| xboxkrnl.exe | 458 | 0x82ACBB8C | __imp__VdQueryVideoMode | unimplemented |
| xboxkrnl.exe | 457 | 0x82ACBB9C | __imp__VdQueryVideoFlags | unimplemented |
| xboxkrnl.exe | 433 | 0x82ACBBAC | __imp__VdCallGraphicsNotificationRoutines | unimplemented |
| xboxkrnl.exe | 453 | 0x82ACBBBC | __imp__VdInitializeScalerCommandBuffer | unimplemented |
| xboxkrnl.exe | 617 | 0x82ACBBCC | __imp__VdRetrainEDRAM | unimplemented |
| xboxkrnl.exe | 618 | 0x82ACBBDC | __imp__VdRetrainEDRAMWorker | unimplemented |
| xboxkrnl.exe | 476 | 0x82ACBBEC | __imp__VdShutdownEngines | unimplemented |
| xboxkrnl.exe | 442 | 0x82ACBBFC | __imp__VdGetCurrentDisplayInformation | unimplemented |
| xboxkrnl.exe | 467 | 0x82ACBC0C | __imp__VdSetDisplayMode | unimplemented |
| xboxkrnl.exe | 469 | 0x82ACBC1C | __imp__VdSetGraphicsInterruptCallback | unimplemented |
| xboxkrnl.exe | 450 | 0x82ACBC2C | __imp__VdInitializeEngines | unimplemented |
| xboxkrnl.exe | 454 | 0x82ACBC3C | __imp__VdIsHSIOTrainingSucceeded | unimplemented |
| xboxkrnl.exe | 436 | 0x82ACBC4C | __imp__VdEnableDisableClockGating | unimplemented |
| xboxkrnl.exe | 82 | 0x82ACBC5C | __imp__KeBugCheck | unimplemented |
| xboxkrnl.exe | 107 | 0x82ACBC6C | __imp__KeLockL2 | unimplemented |
| xboxkrnl.exe | 108 | 0x82ACBC7C | __imp__KeUnlockL2 | unimplemented |
| xboxkrnl.exe | 123 | 0x82ACBC8C | __imp__KeInsertQueueDpc | unimplemented |
| xboxkrnl.exe | 111 | 0x82ACBC9C | __imp__KeInitializeDpc | unimplemented |
| xboxkrnl.exe | 340 | 0x82ACBCAC | __imp__KeTlsGetValue | implemented |
| xboxkrnl.exe | 341 | 0x82ACBCBC | __imp__KeTlsSetValue | implemented |
| xboxkrnl.exe | 338 | 0x82ACBCCC | __imp__KeTlsAlloc | implemented |
| xboxkrnl.exe | 339 | 0x82ACBCDC | __imp__KeTlsFree | unimplemented |
| xam.xex | 57 | 0x82ACBCEC | __imp__NetDll_XNetXnAddrToInAddr | unimplemented |
| xam.xex | 60 | 0x82ACBCFC | __imp__NetDll_XNetInAddrToXnAddr | unimplemented |
| xam.xex | 64 | 0x82ACBD0C | __imp__NetDll_XNetXnAddrToMachineId | unimplemented |
| xam.xex | 69 | 0x82ACBD1C | __imp__NetDll_XNetQosListen | unimplemented |
| xam.xex | 70 | 0x82ACBD2C | __imp__NetDll_XNetQosLookup | unimplemented |
| xam.xex | 72 | 0x82ACBD3C | __imp__NetDll_XNetQosRelease | unimplemented |
| xam.xex | 73 | 0x82ACBD4C | __imp__NetDll_XNetGetTitleXnAddr | unimplemented |
| xam.xex | 1 | 0x82ACBD5C | __imp__NetDll_WSAStartup | implemented |
| xam.xex | 3 | 0x82ACBD6C | __imp__NetDll_socket | unimplemented |
| xam.xex | 4 | 0x82ACBD7C | __imp__NetDll_closesocket | unimplemented |
| xam.xex | 6 | 0x82ACBD8C | __imp__NetDll_ioctlsocket | unimplemented |
| xam.xex | 11 | 0x82ACBD9C | __imp__NetDll_bind | unimplemented |
| xam.xex | 20 | 0x82ACBDAC | __imp__NetDll_recvfrom | unimplemented |
| xam.xex | 24 | 0x82ACBDBC | __imp__NetDll_sendto | unimplemented |
| xam.xex | 1502 | 0x82ACBDCC | __imp__XamAvatarGetManifestLocalUser | unimplemented |
| xam.xex | 1515 | 0x82ACBDDC | __imp__XamAvatarGetMetadataRandom | unimplemented |
| xam.xex | 1521 | 0x82ACBDEC | __imp__XamAvatarManifestGetBodyType | unimplemented |
| xam.xex | 1511 | 0x82ACBDFC | __imp__XamAvatarLoadAnimation | unimplemented |
| xam.xex | 1504 | 0x82ACBE0C | __imp__XamAvatarGetAssetsResultSize | unimplemented |
| xam.xex | 1505 | 0x82ACBE1C | __imp__XamAvatarGetAssets | unimplemented |
| xam.xex | 1506 | 0x82ACBE2C | __imp__XamAvatarGenerateMipMaps | unimplemented |
| xam.xex | 1501 | 0x82ACBE3C | __imp__XamAvatarShutdown | implemented |
| xam.xex | 1500 | 0x82ACBE4C | __imp__XamAvatarInitialize | implemented |
| xam.xex | 1131 | 0x82ACBE5C | __imp__XamShowNuiTroubleshooterUI | implemented |
| xam.xex | 2197 | 0x82ACBE6C | __imp__XamNuiCameraTiltReportStatus | unimplemented |
| xam.xex | 2179 | 0x82ACBE7C | __imp__XamNuiCameraElevationStopMovement | unimplemented |
| xam.xex | 2177 | 0x82ACBE8C | __imp__XamNuiCameraElevationGetAngle | unimplemented |
| xam.xex | 2176 | 0x82ACBE9C | __imp__XamNuiCameraElevationSetAngle | unimplemented |
| xam.xex | 2160 | 0x82ACBEAC | __imp__XamNuiCameraTiltGetStatus | unimplemented |
| xam.xex | 2149 | 0x82ACBEBC | __imp__XamNuiCameraRememberFloor | unimplemented |
| xam.xex | 2157 | 0x82ACBECC | __imp__XamNuiCameraTiltSetCallback | unimplemented |
| xam.xex | 1670 | 0x82ACBEDC | __imp__XamXStudioRequest | unimplemented |
| xam.xex | 617 | 0x82ACBEEC | __imp__XamContentOpenFile | implemented |
| xam.xex | 463 | 0x82ACBEFC | __imp__XamGetCurrentTitleId | unimplemented |
| xam.xex | 2153 | 0x82ACBF0C | __imp__XamUserNuiGetUserIndex | unimplemented |
| xam.xex | 2163 | 0x82ACBF1C | __imp__XamNuiIdentityGetSessionId | unimplemented |
| xam.xex | 2154 | 0x82ACBF2C | __imp__XamUserNuiGetEnrollmentIndex | unimplemented |
| xam.xex | 529 | 0x82ACBF3C | __imp__XamUserGetIndexFromXUID | unimplemented |
| xam.xex | 2121 | 0x82ACBF4C | __imp__XamReadBiometricData | unimplemented |
| xam.xex | 2122 | 0x82ACBF5C | __imp__XamWriteBiometricData | unimplemented |
| xam.xex | 2147 | 0x82ACBF6C | __imp__XamUserNuiEnableBiometric | unimplemented |
| xam.xex | 693 | 0x82ACBF7C | __imp__XamCacheCloseFile | unimplemented |
| xam.xex | 695 | 0x82ACBF8C | __imp__XamCacheReset | unimplemented |
| xam.xex | 692 | 0x82ACBF9C | __imp__XamCacheOpenFile | unimplemented |
| xam.xex | 562 | 0x82ACBFAC | __imp__XamProfileEnumerate | unimplemented |
| xam.xex | 561 | 0x82ACBFBC | __imp__XamProfileCreateEnumerator | unimplemented |
| xam.xex | 1154 | 0x82ACBFCC | __imp__XamXlfsInitializeUploadQueue | unimplemented |
| xam.xex | 1155 | 0x82ACBFDC | __imp__XamXlfsUninitializeUploadQueue | unimplemented |
| xam.xex | 1157 | 0x82ACBFEC | __imp__XamXlfsUnmountUploadQueueInstance | unimplemented |
| xam.xex | 1156 | 0x82ACBFFC | __imp__XamXlfsMountUploadQueueInstance | unimplemented |
| xam.xex | 791 | 0x82ACC00C | __imp__XamSessionRefObjByHandle | unimplemented |
| xam.xex | 790 | 0x82ACC01C | __imp__XamSessionCreateHandle | unimplemented |
| xam.xex | 492 | 0x82ACC02C | __imp__XamFree | unimplemented |
| xam.xex | 490 | 0x82ACC03C | __imp__XamAlloc | unimplemented |
| xam.xex | 537 | 0x82ACC04C | __imp__XamUserReadProfileSettings | implemented |
| xam.xex | 520 | 0x82ACC05C | __imp__XamUserGetDeviceContext | unimplemented |
| xam.xex | 781 | 0x82ACC06C | __imp__XamVoiceHeadsetPresent | unimplemented |
| xam.xex | 783 | 0x82ACC07C | __imp__XamVoiceClose | unimplemented |
| xam.xex | 782 | 0x82ACC08C | __imp__XamVoiceSubmitPacket | unimplemented |
| xam.xex | 780 | 0x82ACC09C | __imp__XamVoiceCreate | unimplemented |
| xam.xex | 748 | 0x82ACC0AC | __imp__XamIsUIActive | implemented |
| xam.xex | 2269 | 0x82ACC0BC | __imp__XamNuiGetDeviceSerialNumber | unimplemented |
| xam.xex | 792 | 0x82ACC0CC | __imp__XamVoiceGetMicArrayStatus | unimplemented |
| xam.xex | 546 | 0x82ACC0DC | __imp__XamUserGetCachedUserFlags | unimplemented |
| xam.xex | 1168 | 0x82ACC0EC | __imp__XamVoiceGetMicArrayAudioEx | unimplemented |
| xam.xex | 1166 | 0x82ACC0FC | __imp__XamVoiceGetMicArrayUnderrunStatus | unimplemented |
| xam.xex | 625 | 0x82ACC10C | __imp__XamContentCreateInternal | unimplemented |
| xam.xex | 624 | 0x82ACC11C | __imp__XamContentDeleteInternal | unimplemented |
| xam.xex | 508 | 0x82ACC12C | __imp__XMsgStartIORequestEx | implemented |
| xam.xex | 400 | 0x82ACC13C | __imp__XamInputGetCapabilities | unimplemented |
| xam.xex | 401 | 0x82ACC14C | __imp__XamInputGetState | implemented |
| xam.xex | 402 | 0x82ACC15C | __imp__XamInputSetState | implemented |
| xam.xex | 408 | 0x82ACC16C | __imp__XamInputGetKeystrokeEx | implemented |
| xboxkrnl.exe | 321 | 0x82ACC17C | __imp__RtlTryEnterCriticalSection | unimplemented |
| xboxkrnl.exe | 504 | 0x82ACC18C | __imp__XAudioGetVoiceCategoryVolume | implemented |
| xboxkrnl.exe | 194 | 0x82ACC19C | __imp__MmMapIoSpace | implemented (XMA stage A stub) |
| xboxkrnl.exe | 548 | 0x82ACC1AC | __imp__XMACreateContext | implemented (XMA stage A stub) |
| xboxkrnl.exe | 550 | 0x82ACC1BC | __imp__XMAReleaseContext | implemented (XMA stage A stub) |
| xboxkrnl.exe | 175 | 0x82ACC1CC | __imp__KeWaitForMultipleObjects | implemented |
| xboxkrnl.exe | 501 | 0x82ACC1DC | __imp__XAudioSubmitRenderDriverFrame | implemented |
| xboxkrnl.exe | 500 | 0x82ACC1EC | __imp__XAudioUnregisterRenderDriverClient | implemented |
| xboxkrnl.exe | 499 | 0x82ACC1FC | __imp__XAudioRegisterRenderDriverClient | implemented |
| xboxkrnl.exe | 511 | 0x82ACC20C | __imp__XAudioGetSpeakerConfig | implemented |
| xboxkrnl.exe | 394 | 0x82ACC21C | __imp__XeCryptRandom | unimplemented |
| xboxkrnl.exe | 184 | 0x82ACC22C | __imp__LDIDestroyDecompression | unimplemented |
| xboxkrnl.exe | 182 | 0x82ACC23C | __imp__LDICreateDecompression | unimplemented |
| xboxkrnl.exe | 738 | 0x82ACC24C | __imp__LDIResetDecompression | unimplemented |
| xboxkrnl.exe | 183 | 0x82ACC25C | __imp__LDIDecompress | unimplemented |
| xboxkrnl.exe | 258 | 0x82ACC26C | __imp__ObCreateObject | unimplemented |
| xboxkrnl.exe | 781 | 0x82ACC27C | __imp__PsCamDeviceRequest | unimplemented |
| xboxkrnl.exe | 820 | 0x82ACC28C | __imp__EtxProducerRegister | implemented |
| xboxkrnl.exe | 821 | 0x82ACC29C | __imp__EtxProducerUnregister | unimplemented |
| xboxkrnl.exe | 146 | 0x82ACC2AC | __imp__KeResumeThread | unimplemented |
| xboxkrnl.exe | 818 | 0x82ACC2BC | __imp__EtxProducerLog | unimplemented |
| xboxkrnl.exe | 582 | 0x82ACC2CC | __imp__XeKeysGetConsoleID | unimplemented |
| xboxkrnl.exe | 303 | 0x82ACC2DC | __imp__RtlInitializeCriticalSectionAndSpinCount | implemented |
| xboxkrnl.exe | 136 | 0x82ACC2EC | __imp__KeReleaseSemaphore | unimplemented |
| xboxkrnl.exe | 116 | 0x82ACC2FC | __imp__KeInitializeSemaphore | unimplemented |
| xboxkrnl.exe | 289 | 0x82ACC30C | __imp__RtlCopyString | unimplemented |
| xboxkrnl.exe | 236 | 0x82ACC31C | __imp__NtQuerySymbolicLinkObject | unimplemented |
| xboxkrnl.exe | 224 | 0x82ACC32C | __imp__NtOpenSymbolicLinkObject | unimplemented |
| xboxkrnl.exe | 117 | 0x82ACC33C | __imp__KeInitializeTimerEx | unimplemented |
| xboxkrnl.exe | 84 | 0x82ACC34C | __imp__KeCancelTimer | unimplemented |
| xboxkrnl.exe | 166 | 0x82ACC35C | __imp__KeSetTimer | unimplemented |
| xboxkrnl.exe | 802 | 0x82ACC36C | __imp__XAudioCaptureRenderDriverFrame | unimplemented |
| xboxkrnl.exe | 844 | 0x82ACC37C | __imp__XAudioGetRenderDriverTic | unimplemented |
| xboxkrnl.exe | 801 | 0x82ACC38C | __imp__XAudioUnregisterRenderDriverMECClient | unimplemented |
| xboxkrnl.exe | 800 | 0x82ACC39C | __imp__XAudioRegisterRenderDriverMECClient | unimplemented |
| xboxkrnl.exe | 317 | 0x82ACC3AC | __imp___snwprintf | unimplemented |
| xboxkrnl.exe | 327 | 0x82ACC3BC | __imp__RtlUnwind | unimplemented |
| xboxkrnl.exe | 93 | 0x82ACC3CC | __imp__KeEnableFpuExceptions | unimplemented |
| xboxkrnl.exe | 281 | 0x82ACC3DC | __imp__RtlCaptureContext | unimplemented |
| xboxkrnl.exe | 1 | 0x82ACC3EC | __imp__DbgBreakPoint | unimplemented |
| xboxkrnl.exe | 149 | 0x82ACC3FC | __imp__KeSaveFloatingPointState | unimplemented |
| xboxkrnl.exe | 144 | 0x82ACC40C | __imp__KeRestoreFloatingPointState | unimplemented |
| xboxkrnl.exe | 295 | 0x82ACC41C | __imp__RtlFreeAnsiString | unimplemented |
| xboxkrnl.exe | 322 | 0x82ACC42C | __imp__RtlUnicodeStringToAnsiString | unimplemented |
| xboxkrnl.exe | 301 | 0x82ACC43C | __imp__RtlInitUnicodeString | unimplemented |
| xboxkrnl.exe | 198 | 0x82ACC44C | __imp__MmQueryStatistics | implemented |
| xboxkrnl.exe | 696 | 0x82ACC45C | __imp__NtCancelIoFile | unimplemented |
| xboxkrnl.exe | 491 | 0x82ACC46C | __imp__HidReadKeys | implemented |
| xboxkrnl.exe | 205 | 0x82ACC47C | __imp__NtCancelTimer | unimplemented |
| xboxkrnl.exe | 250 | 0x82ACC48C | __imp__NtSetTimerEx | unimplemented |
| xboxkrnl.exe | 215 | 0x82ACC49C | __imp__NtCreateTimer | unimplemented |
| xboxkrnl.exe | 292 | 0x82ACC4AC | __imp__RtlDowncaseUnicodeChar | unimplemented |
| xboxkrnl.exe | 212 | 0x82ACC4BC | __imp__NtCreateMutant | unimplemented |
| xboxkrnl.exe | 242 | 0x82ACC4CC | __imp__NtReleaseMutant | unimplemented |
| xboxkrnl.exe | 9 | 0x82ACC4DC | __imp__ExAllocatePool | unimplemented |

## Variable imports

Variable imports: 13 (measured).
Loader slots are bound to local guest storage. Only the executable module/header chain and kernel version
have startup values. Other slots are zero placeholders, with no GPU or device service behind them.

| Import | Guest cell | Ordinal |
|---|---|---|
| __imp__XboxKrnlVersion | 0x820005E4 | 344 |
| __imp__VdHSIOCalibrationLock | 0x82000604 | 449 |
| __imp__VdGpuClockInMHz | 0x82000614 | 448 |
| __imp__KeCertMonitorData | 0x8200064C | 614 |
| __imp__VdGlobalXamDevice | 0x82000660 | 447 |
| __imp__VdGlobalDevice | 0x82000664 | 446 |
| __imp__ExLoadedCommandLine | 0x82000694 | 430 |
| __imp__KeTimeStampBundle | 0x82000758 | 173 |
| __imp__XexExecutableModuleHandle | 0x82000778 | 403 |
| __imp__XboxHardwareInfo | 0x82000798 | 342 |
| __imp__ExEventObjectType | 0x820007B4 | 14 |
| __imp__KeDebugMonitorData | 0x820007D4 | 89 |
| __imp__ExThreadObjectType | 0x820007E8 | 27 |
