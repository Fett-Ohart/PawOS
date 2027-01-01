/*
 * The shapes of the Windows Runtime interfaces for app packages (.appx, .msix)
 *
 * Made with a script from the public interface list in Microsoft's "windows" crate (MIT or Apache 2.0).
 * A function that isn't written yet answers E_NOTIMPL and says its name in the debug log.
 */
#pragma once

struct WinRTPackageVersion { UINT16 Major, Minor, Build, Revision; };
struct WinRTSize { FLOAT Width, Height; };
HRESULT NotThere(const char *Name);

/* {05cee018-f68f-422b-95a4-66679ec77fc0} */
static const GUID WIID_IAddPackageOptions = { 0x05cee018, 0xf68f, 0x422b, { 0x95, 0xa4, 0x66, 0x67, 0x9e, 0xc7, 0x7f, 0xc0 } };
struct IAddPackageOptions : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE DependencyPackageUris(void **) { return NotThere("DependencyPackageUris"); }
    virtual HRESULT STDMETHODCALLTYPE TargetVolume(void **) { return NotThere("TargetVolume"); }
    virtual HRESULT STDMETHODCALLTYPE SetTargetVolume(void *) { return NotThere("SetTargetVolume"); }
    virtual HRESULT STDMETHODCALLTYPE OptionalPackageFamilyNames(void **) { return NotThere("OptionalPackageFamilyNames"); }
    virtual HRESULT STDMETHODCALLTYPE OptionalPackageUris(void **) { return NotThere("OptionalPackageUris"); }
    virtual HRESULT STDMETHODCALLTYPE RelatedPackageUris(void **) { return NotThere("RelatedPackageUris"); }
    virtual HRESULT STDMETHODCALLTYPE ExternalLocationUri(void **) { return NotThere("ExternalLocationUri"); }
    virtual HRESULT STDMETHODCALLTYPE SetExternalLocationUri(void *) { return NotThere("SetExternalLocationUri"); }
    virtual HRESULT STDMETHODCALLTYPE StubPackageOption(INT32 *) { return NotThere("StubPackageOption"); }
    virtual HRESULT STDMETHODCALLTYPE SetStubPackageOption(INT32) { return NotThere("SetStubPackageOption"); }
    virtual HRESULT STDMETHODCALLTYPE DeveloperMode(boolean *) { return NotThere("DeveloperMode"); }
    virtual HRESULT STDMETHODCALLTYPE SetDeveloperMode(boolean) { return NotThere("SetDeveloperMode"); }
    virtual HRESULT STDMETHODCALLTYPE ForceAppShutdown(boolean *) { return NotThere("ForceAppShutdown"); }
    virtual HRESULT STDMETHODCALLTYPE SetForceAppShutdown(boolean) { return NotThere("SetForceAppShutdown"); }
    virtual HRESULT STDMETHODCALLTYPE ForceTargetAppShutdown(boolean *) { return NotThere("ForceTargetAppShutdown"); }
    virtual HRESULT STDMETHODCALLTYPE SetForceTargetAppShutdown(boolean) { return NotThere("SetForceTargetAppShutdown"); }
    virtual HRESULT STDMETHODCALLTYPE ForceUpdateFromAnyVersion(boolean *) { return NotThere("ForceUpdateFromAnyVersion"); }
    virtual HRESULT STDMETHODCALLTYPE SetForceUpdateFromAnyVersion(boolean) { return NotThere("SetForceUpdateFromAnyVersion"); }
    virtual HRESULT STDMETHODCALLTYPE InstallAllResources(boolean *) { return NotThere("InstallAllResources"); }
    virtual HRESULT STDMETHODCALLTYPE SetInstallAllResources(boolean) { return NotThere("SetInstallAllResources"); }
    virtual HRESULT STDMETHODCALLTYPE RequiredContentGroupOnly(boolean *) { return NotThere("RequiredContentGroupOnly"); }
    virtual HRESULT STDMETHODCALLTYPE SetRequiredContentGroupOnly(boolean) { return NotThere("SetRequiredContentGroupOnly"); }
    virtual HRESULT STDMETHODCALLTYPE RetainFilesOnFailure(boolean *) { return NotThere("RetainFilesOnFailure"); }
    virtual HRESULT STDMETHODCALLTYPE SetRetainFilesOnFailure(boolean) { return NotThere("SetRetainFilesOnFailure"); }
    virtual HRESULT STDMETHODCALLTYPE StageInPlace(boolean *) { return NotThere("StageInPlace"); }
    virtual HRESULT STDMETHODCALLTYPE SetStageInPlace(boolean) { return NotThere("SetStageInPlace"); }
    virtual HRESULT STDMETHODCALLTYPE AllowUnsigned(boolean *) { return NotThere("AllowUnsigned"); }
    virtual HRESULT STDMETHODCALLTYPE SetAllowUnsigned(boolean) { return NotThere("SetAllowUnsigned"); }
    virtual HRESULT STDMETHODCALLTYPE DeferRegistrationWhenPackagesAreInUse(boolean *) { return NotThere("DeferRegistrationWhenPackagesAreInUse"); }
    virtual HRESULT STDMETHODCALLTYPE SetDeferRegistrationWhenPackagesAreInUse(boolean) { return NotThere("SetDeferRegistrationWhenPackagesAreInUse"); }
};

/* {ee515828-bf33-40f7-84af-1b6fad2919d7} */
static const GUID WIID_IAddPackageOptions2 = { 0xee515828, 0xbf33, 0x40f7, { 0x84, 0xaf, 0x1b, 0x6f, 0xad, 0x29, 0x19, 0xd7 } };
struct IAddPackageOptions2 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE ExpectedDigests(void **) { return NotThere("ExpectedDigests"); }
    virtual HRESULT STDMETHODCALLTYPE LimitToExistingPackages(boolean *) { return NotThere("LimitToExistingPackages"); }
    virtual HRESULT STDMETHODCALLTYPE SetLimitToExistingPackages(boolean) { return NotThere("SetLimitToExistingPackages"); }
};

/* {2563b9ae-b77d-4c1f-8a7b-20e6ad515ef3} */
static const GUID WIID_IDeploymentResult = { 0x2563b9ae, 0xb77d, 0x4c1f, { 0x8a, 0x7b, 0x20, 0xe6, 0xad, 0x51, 0x5e, 0xf3 } };
struct IDeploymentResult : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE ErrorText(void **) { return NotThere("ErrorText"); }
    virtual HRESULT STDMETHODCALLTYPE ActivityId(GUID *) { return NotThere("ActivityId"); }
    virtual HRESULT STDMETHODCALLTYPE ExtendedErrorCode(HRESULT *) { return NotThere("ExtendedErrorCode"); }
};

/* {fc0e715c-5a01-4bd7-bcf1-381c8c82e04a} */
static const GUID WIID_IDeploymentResult2 = { 0xfc0e715c, 0x5a01, 0x4bd7, { 0xbc, 0xf1, 0x38, 0x1c, 0x8c, 0x82, 0xe0, 0x4a } };
struct IDeploymentResult2 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE IsRegistered(boolean *) { return NotThere("IsRegistered"); }
};

/* {9a7d4b65-5e8f-4fc7-a2e5-7f6925cb8b53} */
static const GUID WIID_IPackageManager = { 0x9a7d4b65, 0x5e8f, 0x4fc7, { 0xa2, 0xe5, 0x7f, 0x69, 0x25, 0xcb, 0x8b, 0x53 } };
struct IPackageManager : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE AddPackageAsync(void *, void *, UINT32, void **) { return NotThere("AddPackageAsync"); }
    virtual HRESULT STDMETHODCALLTYPE UpdatePackageAsync(void *, void *, UINT32, void **) { return NotThere("UpdatePackageAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RemovePackageAsync(void *, void **) { return NotThere("RemovePackageAsync"); }
    virtual HRESULT STDMETHODCALLTYPE StagePackageAsync(void *, void *, void **) { return NotThere("StagePackageAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RegisterPackageAsync(void *, void *, UINT32, void **) { return NotThere("RegisterPackageAsync"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackages(void **) { return NotThere("FindPackages"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByUserSecurityId(void *, void **) { return NotThere("FindPackagesByUserSecurityId"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByNamePublisher(void *, void *, void **) { return NotThere("FindPackagesByNamePublisher"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByUserSecurityIdNamePublisher(void *, void *, void *, void **) { return NotThere("FindPackagesByUserSecurityIdNamePublisher"); }
    virtual HRESULT STDMETHODCALLTYPE FindUsers(void *, void **) { return NotThere("FindUsers"); }
    virtual HRESULT STDMETHODCALLTYPE SetPackageState(void *, INT32) { return NotThere("SetPackageState"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackageByPackageFullName(void *, void **) { return NotThere("FindPackageByPackageFullName"); }
    virtual HRESULT STDMETHODCALLTYPE CleanupPackageForUserAsync(void *, void *, void **) { return NotThere("CleanupPackageForUserAsync"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByPackageFamilyName(void *, void **) { return NotThere("FindPackagesByPackageFamilyName"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByUserSecurityIdPackageFamilyName(void *, void *, void **) { return NotThere("FindPackagesByUserSecurityIdPackageFamilyName"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackageByUserSecurityIdPackageFullName(void *, void *, void **) { return NotThere("FindPackageByUserSecurityIdPackageFullName"); }
};

/* {a7d7d07e-2e66-4093-aed5-e093ed87b3bb} */
static const GUID WIID_IPackageManager10 = { 0xa7d7d07e, 0x2e66, 0x4093, { 0xae, 0xd5, 0xe0, 0x93, 0xed, 0x87, 0xb3, 0xbb } };
struct IPackageManager10 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE ProvisionPackageForAllUsersWithOptionsAsync(void *, void *, void **) { return NotThere("ProvisionPackageForAllUsersWithOptionsAsync"); }
};

/* {12950b24-c77e-4ea7-8859-325318074e15} */
static const GUID WIID_IPackageManager11 = { 0x12950b24, 0xc77e, 0x4ea7, { 0x88, 0x59, 0x32, 0x53, 0x18, 0x07, 0x4e, 0x15 } };
struct IPackageManager11 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE RemovePackageByUriAsync(void *, void *, void **) { return NotThere("RemovePackageByUriAsync"); }
};

/* {5d233adf-f9e3-4d96-b40d-96788e39539f} */
static const GUID WIID_IPackageManager12 = { 0x5d233adf, 0xf9e3, 0x4d96, { 0xb4, 0x0d, 0x96, 0x78, 0x8e, 0x39, 0x53, 0x9f } };
struct IPackageManager12 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE IsPackageRemovalPending(void *, boolean *) { return NotThere("IsPackageRemovalPending"); }
    virtual HRESULT STDMETHODCALLTYPE IsPackageRemovalPendingForUser(void *, void *, boolean *) { return NotThere("IsPackageRemovalPendingForUser"); }
    virtual HRESULT STDMETHODCALLTYPE IsPackageRemovalPendingByUri(void *, boolean *) { return NotThere("IsPackageRemovalPendingByUri"); }
    virtual HRESULT STDMETHODCALLTYPE IsPackageRemovalPendingByUriForUser(void *, void *, boolean *) { return NotThere("IsPackageRemovalPendingByUriForUser"); }
};

/* {f7aad08d-0840-46f2-b5d8-cad47693a095} */
static const GUID WIID_IPackageManager2 = { 0xf7aad08d, 0x0840, 0x46f2, { 0xb5, 0xd8, 0xca, 0xd4, 0x76, 0x93, 0xa0, 0x95 } };
struct IPackageManager2 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE RemovePackageWithOptionsAsync(void *, UINT32, void **) { return NotThere("RemovePackageWithOptionsAsync"); }
    virtual HRESULT STDMETHODCALLTYPE StagePackageWithOptionsAsync(void *, void *, UINT32, void **) { return NotThere("StagePackageWithOptionsAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RegisterPackageByFullNameAsync(void *, void *, UINT32, void **) { return NotThere("RegisterPackageByFullNameAsync"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesWithPackageTypes(UINT32, void **) { return NotThere("FindPackagesWithPackageTypes"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByUserSecurityIdWithPackageTypes(void *, UINT32, void **) { return NotThere("FindPackagesByUserSecurityIdWithPackageTypes"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByNamePublisherWithPackageTypes(void *, void *, UINT32, void **) { return NotThere("FindPackagesByNamePublisherWithPackageTypes"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByUserSecurityIdNamePublisherWithPackageTypes(void *, void *, void *, UINT32, void **) { return NotThere("FindPackagesByUserSecurityIdNamePublisherWithPackageTypes"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByPackageFamilyNameWithPackageTypes(void *, UINT32, void **) { return NotThere("FindPackagesByPackageFamilyNameWithPackageTypes"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackagesByUserSecurityIdPackageFamilyNameWithPackageTypes(void *, void *, UINT32, void **) { return NotThere("FindPackagesByUserSecurityIdPackageFamilyNameWithPackageTypes"); }
    virtual HRESULT STDMETHODCALLTYPE StageUserDataAsync(void *, void **) { return NotThere("StageUserDataAsync"); }
};

/* {daad9948-36f1-41a7-9188-bc263e0dcb72} */
static const GUID WIID_IPackageManager3 = { 0xdaad9948, 0x36f1, 0x41a7, { 0x91, 0x88, 0xbc, 0x26, 0x3e, 0x0d, 0xcb, 0x72 } };
struct IPackageManager3 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE AddPackageVolumeAsync(void *, void **) { return NotThere("AddPackageVolumeAsync"); }
    virtual HRESULT STDMETHODCALLTYPE AddPackageToVolumeAsync(void *, void *, UINT32, void *, void **) { return NotThere("AddPackageToVolumeAsync"); }
    virtual HRESULT STDMETHODCALLTYPE ClearPackageStatus(void *, UINT32) { return NotThere("ClearPackageStatus"); }
    virtual HRESULT STDMETHODCALLTYPE RegisterPackageWithAppDataVolumeAsync(void *, void *, UINT32, void *, void **) { return NotThere("RegisterPackageWithAppDataVolumeAsync"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackageVolumeByName(void *, void **) { return NotThere("FindPackageVolumeByName"); }
    virtual HRESULT STDMETHODCALLTYPE FindPackageVolumes(void **) { return NotThere("FindPackageVolumes"); }
    virtual HRESULT STDMETHODCALLTYPE GetDefaultPackageVolume(void **) { return NotThere("GetDefaultPackageVolume"); }
    virtual HRESULT STDMETHODCALLTYPE MovePackageToVolumeAsync(void *, UINT32, void *, void **) { return NotThere("MovePackageToVolumeAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RemovePackageVolumeAsync(void *, void **) { return NotThere("RemovePackageVolumeAsync"); }
    virtual HRESULT STDMETHODCALLTYPE SetDefaultPackageVolume(void *) { return NotThere("SetDefaultPackageVolume"); }
    virtual HRESULT STDMETHODCALLTYPE SetPackageStatus(void *, UINT32) { return NotThere("SetPackageStatus"); }
    virtual HRESULT STDMETHODCALLTYPE SetPackageVolumeOfflineAsync(void *, void **) { return NotThere("SetPackageVolumeOfflineAsync"); }
    virtual HRESULT STDMETHODCALLTYPE SetPackageVolumeOnlineAsync(void *, void **) { return NotThere("SetPackageVolumeOnlineAsync"); }
    virtual HRESULT STDMETHODCALLTYPE StagePackageToVolumeAsync(void *, void *, UINT32, void *, void **) { return NotThere("StagePackageToVolumeAsync"); }
    virtual HRESULT STDMETHODCALLTYPE StageUserDataWithOptionsAsync(void *, UINT32, void **) { return NotThere("StageUserDataWithOptionsAsync"); }
};

/* {3c719963-bab6-46bf-8ff7-da4719230ae6} */
static const GUID WIID_IPackageManager4 = { 0x3c719963, 0xbab6, 0x46bf, { 0x8f, 0xf7, 0xda, 0x47, 0x19, 0x23, 0x0a, 0xe6 } };
struct IPackageManager4 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE GetPackageVolumesAsync(void **) { return NotThere("GetPackageVolumesAsync"); }
};

/* {711f3117-1afd-4313-978c-9bb6e1b864a7} */
static const GUID WIID_IPackageManager5 = { 0x711f3117, 0x1afd, 0x4313, { 0x97, 0x8c, 0x9b, 0xb6, 0xe1, 0xb8, 0x64, 0xa7 } };
struct IPackageManager5 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE AddPackageToVolumeAndOptionalPackagesAsync(void *, void *, UINT32, void *, void *, void *, void **) { return NotThere("AddPackageToVolumeAndOptionalPackagesAsync"); }
    virtual HRESULT STDMETHODCALLTYPE StagePackageToVolumeAndOptionalPackagesAsync(void *, void *, UINT32, void *, void *, void *, void **) { return NotThere("StagePackageToVolumeAndOptionalPackagesAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RegisterPackageByFamilyNameAndOptionalPackagesAsync(void *, void *, UINT32, void *, void *, void **) { return NotThere("RegisterPackageByFamilyNameAndOptionalPackagesAsync"); }
    virtual HRESULT STDMETHODCALLTYPE DebugSettings(void **) { return NotThere("DebugSettings"); }
};

/* {0847e909-53cd-4e4f-832e-57d180f6e447} */
static const GUID WIID_IPackageManager6 = { 0x0847e909, 0x53cd, 0x4e4f, { 0x83, 0x2e, 0x57, 0xd1, 0x80, 0xf6, 0xe4, 0x47 } };
struct IPackageManager6 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE ProvisionPackageForAllUsersAsync(void *, void **) { return NotThere("ProvisionPackageForAllUsersAsync"); }
    virtual HRESULT STDMETHODCALLTYPE AddPackageByAppInstallerFileAsync(void *, UINT32, void *, void **) { return NotThere("AddPackageByAppInstallerFileAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RequestAddPackageByAppInstallerFileAsync(void *, UINT32, void *, void **) { return NotThere("RequestAddPackageByAppInstallerFileAsync"); }
    virtual HRESULT STDMETHODCALLTYPE AddPackageToVolumeAndRelatedSetAsync(void *, void *, UINT32, void *, void *, void *, void *, void **) { return NotThere("AddPackageToVolumeAndRelatedSetAsync"); }
    virtual HRESULT STDMETHODCALLTYPE StagePackageToVolumeAndRelatedSetAsync(void *, void *, UINT32, void *, void *, void *, void *, void **) { return NotThere("StagePackageToVolumeAndRelatedSetAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RequestAddPackageAsync(void *, void *, UINT32, void *, void *, void *, void **) { return NotThere("RequestAddPackageAsync"); }
};

/* {f28654f4-2ba7-4b80-88d6-be15f9a23fba} */
static const GUID WIID_IPackageManager7 = { 0xf28654f4, 0x2ba7, 0x4b80, { 0x88, 0xd6, 0xbe, 0x15, 0xf9, 0xa2, 0x3f, 0xba } };
struct IPackageManager7 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE RequestAddPackageAndRelatedSetAsync(void *, void *, UINT32, void *, void *, void *, void *, void **) { return NotThere("RequestAddPackageAndRelatedSetAsync"); }
};

/* {b8575330-1298-4ee2-80ee-7f659c5d2782} */
static const GUID WIID_IPackageManager8 = { 0xb8575330, 0x1298, 0x4ee2, { 0x80, 0xee, 0x7f, 0x65, 0x9c, 0x5d, 0x27, 0x82 } };
struct IPackageManager8 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE DeprovisionPackageForAllUsersAsync(void *, void **) { return NotThere("DeprovisionPackageForAllUsersAsync"); }
};

/* {1aa79035-cc71-4b2e-80a6-c7041d8579a7} */
static const GUID WIID_IPackageManager9 = { 0x1aa79035, 0xcc71, 0x4b2e, { 0x80, 0xa6, 0xc7, 0x04, 0x1d, 0x85, 0x79, 0xa7 } };
struct IPackageManager9 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE FindProvisionedPackages(void **) { return NotThere("FindProvisionedPackages"); }
    virtual HRESULT STDMETHODCALLTYPE AddPackageByUriAsync(void *, void *, void **) { return NotThere("AddPackageByUriAsync"); }
    virtual HRESULT STDMETHODCALLTYPE StagePackageByUriAsync(void *, void *, void **) { return NotThere("StagePackageByUriAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RegisterPackageByUriAsync(void *, void *, void **) { return NotThere("RegisterPackageByUriAsync"); }
    virtual HRESULT STDMETHODCALLTYPE RegisterPackagesByFullNameAsync(void *, void *, void **) { return NotThere("RegisterPackagesByFullNameAsync"); }
    virtual HRESULT STDMETHODCALLTYPE SetPackageStubPreference(void *, INT32) { return NotThere("SetPackageStubPreference"); }
    virtual HRESULT STDMETHODCALLTYPE GetPackageStubPreference(void *, INT32 *) { return NotThere("GetPackageStubPreference"); }
};

/* {f6383423-fa09-4cbc-9055-15ca275e2e7e} */
static const GUID WIID_IPackageUserInformation = { 0xf6383423, 0xfa09, 0x4cbc, { 0x90, 0x55, 0x15, 0xca, 0x27, 0x5e, 0x2e, 0x7e } };
struct IPackageUserInformation : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE UserSecurityId(void **) { return NotThere("UserSecurityId"); }
    virtual HRESULT STDMETHODCALLTYPE InstallState(INT32 *) { return NotThere("InstallState"); }
};

/* {677112a7-50d4-496c-8415-0602b4c6d3bf} */
static const GUID WIID_IRegisterPackageOptions = { 0x677112a7, 0x50d4, 0x496c, { 0x84, 0x15, 0x06, 0x02, 0xb4, 0xc6, 0xd3, 0xbf } };
struct IRegisterPackageOptions : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE DependencyPackageUris(void **) { return NotThere("DependencyPackageUris"); }
    virtual HRESULT STDMETHODCALLTYPE AppDataVolume(void **) { return NotThere("AppDataVolume"); }
    virtual HRESULT STDMETHODCALLTYPE SetAppDataVolume(void *) { return NotThere("SetAppDataVolume"); }
    virtual HRESULT STDMETHODCALLTYPE OptionalPackageFamilyNames(void **) { return NotThere("OptionalPackageFamilyNames"); }
    virtual HRESULT STDMETHODCALLTYPE ExternalLocationUri(void **) { return NotThere("ExternalLocationUri"); }
    virtual HRESULT STDMETHODCALLTYPE SetExternalLocationUri(void *) { return NotThere("SetExternalLocationUri"); }
    virtual HRESULT STDMETHODCALLTYPE DeveloperMode(boolean *) { return NotThere("DeveloperMode"); }
    virtual HRESULT STDMETHODCALLTYPE SetDeveloperMode(boolean) { return NotThere("SetDeveloperMode"); }
    virtual HRESULT STDMETHODCALLTYPE ForceAppShutdown(boolean *) { return NotThere("ForceAppShutdown"); }
    virtual HRESULT STDMETHODCALLTYPE SetForceAppShutdown(boolean) { return NotThere("SetForceAppShutdown"); }
    virtual HRESULT STDMETHODCALLTYPE ForceTargetAppShutdown(boolean *) { return NotThere("ForceTargetAppShutdown"); }
    virtual HRESULT STDMETHODCALLTYPE SetForceTargetAppShutdown(boolean) { return NotThere("SetForceTargetAppShutdown"); }
    virtual HRESULT STDMETHODCALLTYPE ForceUpdateFromAnyVersion(boolean *) { return NotThere("ForceUpdateFromAnyVersion"); }
    virtual HRESULT STDMETHODCALLTYPE SetForceUpdateFromAnyVersion(boolean) { return NotThere("SetForceUpdateFromAnyVersion"); }
    virtual HRESULT STDMETHODCALLTYPE InstallAllResources(boolean *) { return NotThere("InstallAllResources"); }
    virtual HRESULT STDMETHODCALLTYPE SetInstallAllResources(boolean) { return NotThere("SetInstallAllResources"); }
    virtual HRESULT STDMETHODCALLTYPE StageInPlace(boolean *) { return NotThere("StageInPlace"); }
    virtual HRESULT STDMETHODCALLTYPE SetStageInPlace(boolean) { return NotThere("SetStageInPlace"); }
    virtual HRESULT STDMETHODCALLTYPE AllowUnsigned(boolean *) { return NotThere("AllowUnsigned"); }
    virtual HRESULT STDMETHODCALLTYPE SetAllowUnsigned(boolean) { return NotThere("SetAllowUnsigned"); }
    virtual HRESULT STDMETHODCALLTYPE DeferRegistrationWhenPackagesAreInUse(boolean *) { return NotThere("DeferRegistrationWhenPackagesAreInUse"); }
    virtual HRESULT STDMETHODCALLTYPE SetDeferRegistrationWhenPackagesAreInUse(boolean) { return NotThere("SetDeferRegistrationWhenPackagesAreInUse"); }
};

/* {0b110c9c-b95d-4c56-bd36-6d656800d06b} */
static const GUID WIID_IStagePackageOptions = { 0x0b110c9c, 0xb95d, 0x4c56, { 0xbd, 0x36, 0x6d, 0x65, 0x68, 0x00, 0xd0, 0x6b } };
struct IStagePackageOptions : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE DependencyPackageUris(void **) { return NotThere("DependencyPackageUris"); }
    virtual HRESULT STDMETHODCALLTYPE TargetVolume(void **) { return NotThere("TargetVolume"); }
    virtual HRESULT STDMETHODCALLTYPE SetTargetVolume(void *) { return NotThere("SetTargetVolume"); }
    virtual HRESULT STDMETHODCALLTYPE OptionalPackageFamilyNames(void **) { return NotThere("OptionalPackageFamilyNames"); }
    virtual HRESULT STDMETHODCALLTYPE OptionalPackageUris(void **) { return NotThere("OptionalPackageUris"); }
    virtual HRESULT STDMETHODCALLTYPE RelatedPackageUris(void **) { return NotThere("RelatedPackageUris"); }
    virtual HRESULT STDMETHODCALLTYPE ExternalLocationUri(void **) { return NotThere("ExternalLocationUri"); }
    virtual HRESULT STDMETHODCALLTYPE SetExternalLocationUri(void *) { return NotThere("SetExternalLocationUri"); }
    virtual HRESULT STDMETHODCALLTYPE StubPackageOption(INT32 *) { return NotThere("StubPackageOption"); }
    virtual HRESULT STDMETHODCALLTYPE SetStubPackageOption(INT32) { return NotThere("SetStubPackageOption"); }
    virtual HRESULT STDMETHODCALLTYPE DeveloperMode(boolean *) { return NotThere("DeveloperMode"); }
    virtual HRESULT STDMETHODCALLTYPE SetDeveloperMode(boolean) { return NotThere("SetDeveloperMode"); }
    virtual HRESULT STDMETHODCALLTYPE ForceUpdateFromAnyVersion(boolean *) { return NotThere("ForceUpdateFromAnyVersion"); }
    virtual HRESULT STDMETHODCALLTYPE SetForceUpdateFromAnyVersion(boolean) { return NotThere("SetForceUpdateFromAnyVersion"); }
    virtual HRESULT STDMETHODCALLTYPE InstallAllResources(boolean *) { return NotThere("InstallAllResources"); }
    virtual HRESULT STDMETHODCALLTYPE SetInstallAllResources(boolean) { return NotThere("SetInstallAllResources"); }
    virtual HRESULT STDMETHODCALLTYPE RequiredContentGroupOnly(boolean *) { return NotThere("RequiredContentGroupOnly"); }
    virtual HRESULT STDMETHODCALLTYPE SetRequiredContentGroupOnly(boolean) { return NotThere("SetRequiredContentGroupOnly"); }
    virtual HRESULT STDMETHODCALLTYPE StageInPlace(boolean *) { return NotThere("StageInPlace"); }
    virtual HRESULT STDMETHODCALLTYPE SetStageInPlace(boolean) { return NotThere("SetStageInPlace"); }
    virtual HRESULT STDMETHODCALLTYPE AllowUnsigned(boolean *) { return NotThere("AllowUnsigned"); }
    virtual HRESULT STDMETHODCALLTYPE SetAllowUnsigned(boolean) { return NotThere("SetAllowUnsigned"); }
};

/* {163c792f-bd75-413c-bf23-b1fe7b95d825} */
static const GUID WIID_IPackage = { 0x163c792f, 0xbd75, 0x413c, { 0xbf, 0x23, 0xb1, 0xfe, 0x7b, 0x95, 0xd8, 0x25 } };
struct IPackage : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Id(void **) { return NotThere("Id"); }
    virtual HRESULT STDMETHODCALLTYPE InstalledLocation(void **) { return NotThere("InstalledLocation"); }
    virtual HRESULT STDMETHODCALLTYPE IsFramework(boolean *) { return NotThere("IsFramework"); }
    virtual HRESULT STDMETHODCALLTYPE Dependencies(void **) { return NotThere("Dependencies"); }
};

/* {a6612fb6-7688-4ace-95fb-359538e7aa01} */
static const GUID WIID_IPackage2 = { 0xa6612fb6, 0x7688, 0x4ace, { 0x95, 0xfb, 0x35, 0x95, 0x38, 0xe7, 0xaa, 0x01 } };
struct IPackage2 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE DisplayName(void **) { return NotThere("DisplayName"); }
    virtual HRESULT STDMETHODCALLTYPE PublisherDisplayName(void **) { return NotThere("PublisherDisplayName"); }
    virtual HRESULT STDMETHODCALLTYPE Description(void **) { return NotThere("Description"); }
    virtual HRESULT STDMETHODCALLTYPE Logo(void **) { return NotThere("Logo"); }
    virtual HRESULT STDMETHODCALLTYPE IsResourcePackage(boolean *) { return NotThere("IsResourcePackage"); }
    virtual HRESULT STDMETHODCALLTYPE IsBundle(boolean *) { return NotThere("IsBundle"); }
    virtual HRESULT STDMETHODCALLTYPE IsDevelopmentMode(boolean *) { return NotThere("IsDevelopmentMode"); }
};

/* {5f738b61-f86a-4917-93d1-f1ee9d3b35d9} */
static const GUID WIID_IPackage3 = { 0x5f738b61, 0xf86a, 0x4917, { 0x93, 0xd1, 0xf1, 0xee, 0x9d, 0x3b, 0x35, 0xd9 } };
struct IPackage3 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Status(void **) { return NotThere("Status"); }
    virtual HRESULT STDMETHODCALLTYPE InstalledDate(INT64 *) { return NotThere("InstalledDate"); }
    virtual HRESULT STDMETHODCALLTYPE GetAppListEntriesAsync(void **) { return NotThere("GetAppListEntriesAsync"); }
};

/* {65aed1ae-b95b-450c-882b-6255187f397e} */
static const GUID WIID_IPackage4 = { 0x65aed1ae, 0xb95b, 0x450c, { 0x88, 0x2b, 0x62, 0x55, 0x18, 0x7f, 0x39, 0x7e } };
struct IPackage4 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE SignatureKind(INT32 *) { return NotThere("SignatureKind"); }
    virtual HRESULT STDMETHODCALLTYPE IsOptional(boolean *) { return NotThere("IsOptional"); }
    virtual HRESULT STDMETHODCALLTYPE VerifyContentIntegrityAsync(void **) { return NotThere("VerifyContentIntegrityAsync"); }
};

/* {86ff8d31-a2e4-45e0-9732-283a6d88fde1} */
static const GUID WIID_IPackage7 = { 0x86ff8d31, 0xa2e4, 0x45e0, { 0x97, 0x32, 0x28, 0x3a, 0x6d, 0x88, 0xfd, 0xe1 } };
struct IPackage7 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE MutableLocation(void **) { return NotThere("MutableLocation"); }
    virtual HRESULT STDMETHODCALLTYPE EffectiveLocation(void **) { return NotThere("EffectiveLocation"); }
};

/* {2c584f7b-ce2a-4be6-a093-77cfbb2a7ea1} */
static const GUID WIID_IPackage8 = { 0x2c584f7b, 0xce2a, 0x4be6, { 0xa0, 0x93, 0x77, 0xcf, 0xbb, 0x2a, 0x7e, 0xa1 } };
struct IPackage8 : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE EffectiveExternalLocation(void **) { return NotThere("EffectiveExternalLocation"); }
    virtual HRESULT STDMETHODCALLTYPE MachineExternalLocation(void **) { return NotThere("MachineExternalLocation"); }
    virtual HRESULT STDMETHODCALLTYPE UserExternalLocation(void **) { return NotThere("UserExternalLocation"); }
    virtual HRESULT STDMETHODCALLTYPE InstalledPath(void **) { return NotThere("InstalledPath"); }
    virtual HRESULT STDMETHODCALLTYPE MutablePath(void **) { return NotThere("MutablePath"); }
    virtual HRESULT STDMETHODCALLTYPE EffectivePath(void **) { return NotThere("EffectivePath"); }
    virtual HRESULT STDMETHODCALLTYPE EffectiveExternalPath(void **) { return NotThere("EffectiveExternalPath"); }
    virtual HRESULT STDMETHODCALLTYPE MachineExternalPath(void **) { return NotThere("MachineExternalPath"); }
    virtual HRESULT STDMETHODCALLTYPE UserExternalPath(void **) { return NotThere("UserExternalPath"); }
    virtual HRESULT STDMETHODCALLTYPE GetLogoAsRandomAccessStreamReference(WinRTSize, void **) { return NotThere("GetLogoAsRandomAccessStreamReference"); }
    virtual HRESULT STDMETHODCALLTYPE GetAppListEntries(void **) { return NotThere("GetAppListEntries"); }
    virtual HRESULT STDMETHODCALLTYPE IsStub(boolean *) { return NotThere("IsStub"); }
};

/* {1adb665e-37c7-4790-9980-dd7ae74e8bb2} */
static const GUID WIID_IPackageId = { 0x1adb665e, 0x37c7, 0x4790, { 0x99, 0x80, 0xdd, 0x7a, 0xe7, 0x4e, 0x8b, 0xb2 } };
struct IPackageId : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE Name(void **) { return NotThere("Name"); }
    virtual HRESULT STDMETHODCALLTYPE Version(WinRTPackageVersion *) { return NotThere("Version"); }
    virtual HRESULT STDMETHODCALLTYPE Architecture(INT32 *) { return NotThere("Architecture"); }
    virtual HRESULT STDMETHODCALLTYPE ResourceId(void **) { return NotThere("ResourceId"); }
    virtual HRESULT STDMETHODCALLTYPE Publisher(void **) { return NotThere("Publisher"); }
    virtual HRESULT STDMETHODCALLTYPE PublisherId(void **) { return NotThere("PublisherId"); }
    virtual HRESULT STDMETHODCALLTYPE FullName(void **) { return NotThere("FullName"); }
    virtual HRESULT STDMETHODCALLTYPE FamilyName(void **) { return NotThere("FamilyName"); }
};

/* {5fe74f71-a365-4c09-a02d-046d525ea1da} */
static const GUID WIID_IPackageStatus = { 0x5fe74f71, 0xa365, 0x4c09, { 0xa0, 0x2d, 0x04, 0x6d, 0x52, 0x5e, 0xa1, 0xda } };
struct IPackageStatus : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE VerifyIsOK(boolean *) { return NotThere("VerifyIsOK"); }
    virtual HRESULT STDMETHODCALLTYPE NotAvailable(boolean *) { return NotThere("NotAvailable"); }
    virtual HRESULT STDMETHODCALLTYPE PackageOffline(boolean *) { return NotThere("PackageOffline"); }
    virtual HRESULT STDMETHODCALLTYPE DataOffline(boolean *) { return NotThere("DataOffline"); }
    virtual HRESULT STDMETHODCALLTYPE Disabled(boolean *) { return NotThere("Disabled"); }
    virtual HRESULT STDMETHODCALLTYPE NeedsRemediation(boolean *) { return NotThere("NeedsRemediation"); }
    virtual HRESULT STDMETHODCALLTYPE LicenseIssue(boolean *) { return NotThere("LicenseIssue"); }
    virtual HRESULT STDMETHODCALLTYPE Modified(boolean *) { return NotThere("Modified"); }
    virtual HRESULT STDMETHODCALLTYPE Tampered(boolean *) { return NotThere("Tampered"); }
    virtual HRESULT STDMETHODCALLTYPE DependencyIssue(boolean *) { return NotThere("DependencyIssue"); }
    virtual HRESULT STDMETHODCALLTYPE Servicing(boolean *) { return NotThere("Servicing"); }
    virtual HRESULT STDMETHODCALLTYPE DeploymentInProgress(boolean *) { return NotThere("DeploymentInProgress"); }
};

/* {9e365e57-48b2-4160-956f-c7385120bbfc} */
static const GUID WIID_IUriRuntimeClass = { 0x9e365e57, 0x48b2, 0x4160, { 0x95, 0x6f, 0xc7, 0x38, 0x51, 0x20, 0xbb, 0xfc } };
struct IUriRuntimeClass : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE AbsoluteUri(void **) { return NotThere("AbsoluteUri"); }
    virtual HRESULT STDMETHODCALLTYPE DisplayUri(void **) { return NotThere("DisplayUri"); }
    virtual HRESULT STDMETHODCALLTYPE Domain(void **) { return NotThere("Domain"); }
    virtual HRESULT STDMETHODCALLTYPE Extension(void **) { return NotThere("Extension"); }
    virtual HRESULT STDMETHODCALLTYPE Fragment(void **) { return NotThere("Fragment"); }
    virtual HRESULT STDMETHODCALLTYPE Host(void **) { return NotThere("Host"); }
    virtual HRESULT STDMETHODCALLTYPE Password(void **) { return NotThere("Password"); }
    virtual HRESULT STDMETHODCALLTYPE Path(void **) { return NotThere("Path"); }
    virtual HRESULT STDMETHODCALLTYPE Query(void **) { return NotThere("Query"); }
    virtual HRESULT STDMETHODCALLTYPE QueryParsed(void **) { return NotThere("QueryParsed"); }
    virtual HRESULT STDMETHODCALLTYPE RawUri(void **) { return NotThere("RawUri"); }
    virtual HRESULT STDMETHODCALLTYPE SchemeName(void **) { return NotThere("SchemeName"); }
    virtual HRESULT STDMETHODCALLTYPE UserName(void **) { return NotThere("UserName"); }
    virtual HRESULT STDMETHODCALLTYPE Port(INT32 *) { return NotThere("Port"); }
    virtual HRESULT STDMETHODCALLTYPE Suspicious(boolean *) { return NotThere("Suspicious"); }
    virtual HRESULT STDMETHODCALLTYPE Equals(void *, boolean *) { return NotThere("Equals"); }
    virtual HRESULT STDMETHODCALLTYPE CombineUri(void *, void **) { return NotThere("CombineUri"); }
};

/* {44a9796f-723e-4fdf-a218-033e75b0c084} */
static const GUID WIID_IUriRuntimeClassFactory = { 0x44a9796f, 0x723e, 0x4fdf, { 0xa2, 0x18, 0x03, 0x3e, 0x75, 0xb0, 0xc0, 0x84 } };
struct IUriRuntimeClassFactory : public IInspectable
{
    virtual HRESULT STDMETHODCALLTYPE CreateUri(void *, void **) { return NotThere("CreateUri"); }
    virtual HRESULT STDMETHODCALLTYPE CreateWithRelativeUri(void *, void *, void **) { return NotThere("CreateWithRelativeUri"); }
};

