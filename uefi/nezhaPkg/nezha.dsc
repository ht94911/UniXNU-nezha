# SPDX-License-Identifier: BSD-2-Clause-Patent
# nezha (Xiaomi 17 Ultra, SM8850) source-only configuration, after the cas profile. No vendor DXE.
[Defines]
  PLATFORM_NAME = nezha
  PLATFORM_GUID = 4c7a9e21-58b3-4f0d-a6e2-91d3b5c7f804
  PLATFORM_VERSION = 0.1
  DSC_SPECIFICATION = 0x0001001B
  OUTPUT_DIRECTORY = $(NEZHA_BUILD_DIR)
  SUPPORTED_ARCHITECTURES = AARCH64
  BUILD_TARGETS = DEBUG
  SKUID_IDENTIFIER = DEFAULT
  FLASH_DEFINITION = nezhaPkg/nezha.fdf
  DEFINE NEZHA_BUILD_DIR = Build/nezhaPkg
  DEFINE SOC_TYPE = 0
  DEFINE ENABLE_SECUREBOOT = 0
  DEFINE FD_BASE = 0xc4800000
  DEFINE FD_SIZE = 0x00800000
  DEFINE FD_BLOCKS = 0x800

[BuildOptions]
  # Do not embed output-directory-dependent CodeView/PDB records in EFI images.
  *_CLANGPDB_*_DLINK_FLAGS = /DEBUG:NONE
  *_CLANGPDB_*_CC_FLAGS = -Wno-unused-const-variable -Wno-sometimes-uninitialized -Wno-unaligned-access -Wno-deprecated-non-prototype
  *_CLANGPDB_AARCH64_CC_FLAGS = -march=armv8.2-a+crypto+rcpc -D CLANG -D ENABLE_SECUREBOOT=0 -D __DEPRECATED_AARCH64_4K_RUNTIME_GRANULARITY
[BuildOptions.common.EDKII.SEC]
  *_CLANGPDB_*_DLINK_FLAGS = /ALIGN:0x1000 /FILEALIGN:0x1000
[BuildOptions.common.EDKII.DXE_CORE,BuildOptions.common.EDKII.DXE_DRIVER,BuildOptions.common.EDKII.UEFI_APPLICATION]
  *_CLANGPDB_*_DLINK_FLAGS = /ALIGN:0x1000
[BuildOptions.common.EDKII.DXE_RUNTIME_DRIVER]
  *_CLANGPDB_*_DLINK_FLAGS = /ALIGN:0x10000

!include MdePkg/MdeLibs.dsc.inc

[PcdsFixedAtBuild]
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVendor|L"UniXNU nezha development"
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVersionString|L"nezha-n1-001"
  gEfiMdeModulePkgTokenSpaceGuid.PcdEmuVariableNvModeEnable|TRUE
  gEfiMdeModulePkgTokenSpaceGuid.PcdResetOnMemoryTypeInformationChange|FALSE
  gEfiMdeModulePkgTokenSpaceGuid.PcdMaxVariableSize|0x2000
  gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask|0x2F
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x800000CF
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferWidth|1200
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferHeight|2608
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferColorDepth|32
  gSiliciumPkgTokenSpaceGuid.PcdFrameBufferDelay|0
  gEfiMdePkgTokenSpaceGuid.PcdReportStatusCodePropertyMask|0
  gEfiMdePkgTokenSpaceGuid.PcdPerformanceLibraryPropertyMask|0
  gEfiMdePkgTokenSpaceGuid.PcdUefiLibMaxPrintBufferSize|1024
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x80000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x13000000
  gArmPlatformTokenSpaceGuid.PcdCPUCoresStackBase|0xc5800000
  gArmPlatformTokenSpaceGuid.PcdCPUCorePrimaryStackSize|0x40000
  gArmPlatformTokenSpaceGuid.PcdCoreCount|8
  gArmPlatformTokenSpaceGuid.PcdClusterCount|2
  gArmTokenSpaceGuid.PcdGicDistributorBase|0x17000000
  gArmTokenSpaceGuid.PcdGicRedistributorsBase|0x17080000
  gArmTokenSpaceGuid.PcdMonitorConduitHvc|FALSE
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiACPIReclaimMemory|0
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiACPIMemoryNVS|0
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiReservedMemoryType|0
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiRuntimeServicesData|300
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiRuntimeServicesCode|150
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiBootServicesCode|1000
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiBootServicesData|800
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiLoaderCode|10
  gEmbeddedTokenSpaceGuid.PcdMemoryTypeEfiLoaderData|0
[PcdsFeatureFlag]
  gEmbeddedTokenSpaceGuid.PcdPrePiProduceMemoryTypeInformationHob|TRUE
  gEfiMdePkgTokenSpaceGuid.PcdComponentNameDisable|TRUE
  gEfiMdePkgTokenSpaceGuid.PcdDriverDiagnosticsDisable|TRUE
  gEfiMdePkgTokenSpaceGuid.PcdComponentName2Disable|TRUE
  gEfiMdePkgTokenSpaceGuid.PcdDriverDiagnostics2Disable|TRUE

!include nezhaPkg/Include/Libraries.dsc.inc

[Components]
  nezhaPkg/Sec/Sec.inf {
    <LibraryClasses>
      NULL|MdeModulePkg/Library/LzmaCustomDecompressLib/LzmaCustomDecompressLib.inf
  }
!include nezhaPkg/Include/Components.dsc.inc
