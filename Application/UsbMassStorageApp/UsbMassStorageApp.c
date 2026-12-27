/** @file
  USB Mass Storage (Bulk-Only Transport / SCSI) UEFI application for Exynos4 phones.

  Exposes the raw microSD card (SdCardDxe BlockIo) over EFI_USBFN_IO_PROTOCOL
  (UsbFnDxe DWC2) so a Linux/Windows host can mount EFIESP, MainOS, and Data
  directly over USB without removing the microSD card.

  FILE_GUID matches SimpleInit's gLinuxSimpleMassStorageGuid.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <IndustryStandard/Usb.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/DevicePathLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/UsbFunctionIo.h>

#define UMS_VID           0x1209
#define UMS_PID           0x0002
#define UMS_EP_NUM        1
#define UMS_MAX_XFER      (64 * 1024)

#define CBW_SIGNATURE     0x43425355U  // 'USBC'
#define CSW_SIGNATURE     0x53425355U  // 'USBS'
#define CSW_OK            0
#define CSW_FAILED        1

#define SCSI_TEST_UNIT_READY        0x00
#define SCSI_REQUEST_SENSE          0x03
#define SCSI_INQUIRY                0x12
#define SCSI_MODE_SENSE_6           0x1A
#define SCSI_START_STOP_UNIT        0x1B
#define SCSI_PREVENT_ALLOW_REMOVAL  0x1E
#define SCSI_READ_FORMAT_CAPACITIES 0x23
#define SCSI_READ_CAPACITY_10       0x25
#define SCSI_READ_10                0x28
#define SCSI_WRITE_10               0x2A
#define SCSI_SYNCHRONIZE_CACHE_10   0x35

#pragma pack (1)
typedef struct {
  UINT32  Signature;
  UINT32  Tag;
  UINT32  DataTransferLength;
  UINT8   Flags;
  UINT8   Lun;
  UINT8   CbLength;
  UINT8   Cb[16];
} USB_CBW;

typedef struct {
  UINT32  Signature;
  UINT32  Tag;
  UINT32  DataResidue;
  UINT8   Status;
} USB_CSW;
#pragma pack ()

STATIC EFI_GUID mSdVendorGuid =
  { 0x6b5f2cf0, 0x8a3d, 0x4c1e, { 0x9a, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x02 } };

STATIC EFI_GUID mUsbLogPauseGuid =
  { 0x9d3f4a71, 0x5c20, 0x4b8e, { 0xa1, 0x77, 0x6e, 0x24, 0x41, 0x10, 0x44, 0x99 } };

STATIC EFI_USB_DEVICE_DESCRIPTOR mDevice = {
  sizeof (EFI_USB_DEVICE_DESCRIPTOR), USB_DESC_TYPE_DEVICE,
  0x0200, 0x00, 0x00, 0x00, 64,
  UMS_VID, UMS_PID, 0x0100,
  1, 2, 3, 1
};

STATIC EFI_USB_CONFIG_DESCRIPTOR mConfig = {
  sizeof (EFI_USB_CONFIG_DESCRIPTOR), USB_DESC_TYPE_CONFIG,
  0, 1, 1, 0, 0x80, 250
};

STATIC EFI_USB_INTERFACE_DESCRIPTOR mInterface = {
  sizeof (EFI_USB_INTERFACE_DESCRIPTOR), USB_DESC_TYPE_INTERFACE,
  0, 0, 2, 0x08, 0x06, 0x50, 0   // Mass Storage / SCSI / Bulk-Only
};

STATIC EFI_USB_ENDPOINT_DESCRIPTOR mEpIn = {
  sizeof (EFI_USB_ENDPOINT_DESCRIPTOR), USB_DESC_TYPE_ENDPOINT,
  0x80 | UMS_EP_NUM, USB_ENDPOINT_BULK, 512, 0
};

STATIC EFI_USB_ENDPOINT_DESCRIPTOR mEpOut = {
  sizeof (EFI_USB_ENDPOINT_DESCRIPTOR), USB_DESC_TYPE_ENDPOINT,
  UMS_EP_NUM, USB_ENDPOINT_BULK, 512, 0
};

STATIC EFI_USB_ENDPOINT_DESCRIPTOR *mEndpoints[]   = { &mEpIn, &mEpOut };
STATIC EFI_USB_INTERFACE_INFO      mIntfInfo       = { &mInterface, mEndpoints };
STATIC EFI_USB_INTERFACE_INFO      *mIntfTable[]   = { &mIntfInfo };
STATIC EFI_USB_CONFIG_INFO         mConfigInfo     = { &mConfig, mIntfTable };
STATIC EFI_USB_CONFIG_INFO         *mConfigTable[] = { &mConfigInfo };
STATIC EFI_USB_DEVICE_INFO         mDeviceInfo     = { &mDevice, mConfigTable };

typedef enum {
  UmsStateCbw,
  UmsStateDataIn,
  UmsStateDataOut,
  UmsStateCsw
} UMS_STATE;

STATIC EFI_USBFN_IO_PROTOCOL  *mIo;
STATIC EFI_BLOCK_IO_PROTOCOL  *mBlk;
STATIC UMS_STATE              mState;
STATIC BOOLEAN                mXferActive;
STATIC USB_CBW                mCbw;
STATIC USB_CSW                mCsw;
STATIC UINT8                  mEp0Buf[64];
STATIC UINT8                  *mDataBuf;
STATIC UINT32                 mLba;
STATIC UINT32                 mBlocksLeft;
STATIC UINT32                 mChunkBlocks;
STATIC UINT64                 mReads;
STATIC UINT64                 mWrites;

STATIC UINT32
Be32 (
  IN CONST UINT8  *P
  )
{
  return ((UINT32)P[0] << 24) | ((UINT32)P[1] << 16) | ((UINT32)P[2] << 8) | P[3];
}

STATIC UINT16
Be16 (
  IN CONST UINT8  *P
  )
{
  return (UINT16)(((UINT16)P[0] << 8) | P[1]);
}

STATIC VOID
PutBe32 (
  OUT UINT8   *P,
  IN  UINT32  V
  )
{
  P[0] = (UINT8)(V >> 24);
  P[1] = (UINT8)(V >> 16);
  P[2] = (UINT8)(V >> 8);
  P[3] = (UINT8)V;
}

STATIC
EFI_STATUS
FindMicroSdBlockIo (
  OUT EFI_BLOCK_IO_PROTOCOL  **OutBlk
  )
{
  EFI_STATUS                Status;
  EFI_HANDLE                *Handles;
  UINTN                     Count;
  UINTN                     Idx;
  EFI_BLOCK_IO_PROTOCOL     *Blk;
  EFI_DEVICE_PATH_PROTOCOL  *Dp;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiBlockIoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return Status;
  }

  for (Idx = 0; Idx < Count; Idx++) {
    Status = gBS->HandleProtocol (Handles[Idx], &gEfiBlockIoProtocolGuid, (VOID **)&Blk);
    if (EFI_ERROR (Status) || Blk->Media->LogicalPartition || !Blk->Media->MediaPresent) {
      continue;
    }
    Status = gBS->HandleProtocol (Handles[Idx], &gEfiDevicePathProtocolGuid, (VOID **)&Dp);
    if (EFI_ERROR (Status)) {
      continue;
    }
    if ((DevicePathType (Dp) == HARDWARE_DEVICE_PATH) &&
        (DevicePathSubType (Dp) == HW_VENDOR_DP) &&
        CompareGuid (&((VENDOR_DEVICE_PATH *)Dp)->Guid, &mSdVendorGuid))
    {
      *OutBlk = Blk;
      gBS->FreePool (Handles);
      return EFI_SUCCESS;
    }
  }

  gBS->FreePool (Handles);
  return EFI_NOT_FOUND;
}

STATIC VOID
PostCbw (
  VOID
  )
{
  UINTN  Len = sizeof (mCbw);

  mState      = UmsStateCbw;
  mXferActive = TRUE;
  if (EFI_ERROR (mIo->Transfer (mIo, UMS_EP_NUM, EfiUsbEndpointDirectionHostOut, &Len, &mCbw))) {
    mXferActive = FALSE;
  }
}

STATIC VOID
SendCsw (
  IN UINT8   Status,
  IN UINT32  Residue
  )
{
  UINTN  Len = sizeof (mCsw);

  mCsw.Signature   = CSW_SIGNATURE;
  mCsw.Tag         = mCbw.Tag;
  mCsw.DataResidue = Residue;
  mCsw.Status      = Status;
  mState           = UmsStateCsw;
  mXferActive      = TRUE;
  if (EFI_ERROR (mIo->Transfer (mIo, UMS_EP_NUM, EfiUsbEndpointDirectionHostIn, &Len, &mCsw))) {
    mXferActive = FALSE;
  }
}

STATIC VOID
SendDataIn (
  IN UINTN  Len
  )
{
  mState      = UmsStateDataIn;
  mXferActive = TRUE;
  if (EFI_ERROR (mIo->Transfer (mIo, UMS_EP_NUM, EfiUsbEndpointDirectionHostIn, &Len, mDataBuf))) {
    mXferActive = FALSE;
    SendCsw (CSW_FAILED, (UINT32)Len);
  }
}

STATIC VOID
StartReadChunk (
  VOID
  )
{
  UINT32      MaxBlocks = UMS_MAX_XFER / mBlk->Media->BlockSize;
  UINT32      N         = MIN (mBlocksLeft, MaxBlocks);
  UINTN       Bytes     = (UINTN)N * mBlk->Media->BlockSize;
  EFI_STATUS  Status;

  mChunkBlocks = N;
  Status = mBlk->ReadBlocks (mBlk, mBlk->Media->MediaId, mLba, Bytes, mDataBuf);
  if (EFI_ERROR (Status)) {
    mBlocksLeft = 0;
    SendCsw (CSW_FAILED, mCbw.DataTransferLength);
    return;
  }
  mReads += N;
  SendDataIn (Bytes);
}

STATIC VOID
StartWriteChunk (
  VOID
  )
{
  UINT32  MaxBlocks = UMS_MAX_XFER / mBlk->Media->BlockSize;
  UINT32  N         = MIN (mBlocksLeft, MaxBlocks);
  UINTN   Bytes     = (UINTN)N * mBlk->Media->BlockSize;

  mChunkBlocks = N;
  mState       = UmsStateDataOut;
  mXferActive  = TRUE;
  if (EFI_ERROR (mIo->Transfer (mIo, UMS_EP_NUM, EfiUsbEndpointDirectionHostOut, &Bytes, mDataBuf))) {
    mXferActive = FALSE;
    mBlocksLeft = 0;
    SendCsw (CSW_FAILED, mCbw.DataTransferLength);
  }
}

STATIC VOID
HandleCbw (
  VOID
  )
{
  UINT8   Op = mCbw.Cb[0];
  UINT32  AllocLen;

  if (mCbw.Signature != CBW_SIGNATURE) {
    PostCbw ();
    return;
  }

  mBlocksLeft = 0;
  switch (Op) {
    case SCSI_TEST_UNIT_READY:
    case SCSI_PREVENT_ALLOW_REMOVAL:
    case SCSI_START_STOP_UNIT:
      SendCsw (CSW_OK, 0);
      break;

    case SCSI_SYNCHRONIZE_CACHE_10:
      mBlk->FlushBlocks (mBlk);
      SendCsw (CSW_OK, 0);
      break;

    case SCSI_INQUIRY:
      ZeroMem (mDataBuf, 36);
      mDataBuf[0] = 0x00;  // Direct-access block device
      mDataBuf[1] = 0x80;  // Removable
      mDataBuf[2] = 0x02;  // SPC
      mDataBuf[3] = 0x02;
      mDataBuf[4] = 31;
      CopyMem (&mDataBuf[8],  "Samsung ", 8);
#ifdef BOARD_I9100
      CopyMem (&mDataBuf[16], "GT-I9100 microSD", 16);
#else
      CopyMem (&mDataBuf[16], "GT-N7000 microSD", 16);
#endif
      CopyMem (&mDataBuf[32], "1.00", 4);
      AllocLen = MIN (36u, mCbw.DataTransferLength);
      SendDataIn (AllocLen);
      break;

    case SCSI_REQUEST_SENSE:
      ZeroMem (mDataBuf, 18);
      mDataBuf[0] = 0x70;
      mDataBuf[7] = 10;
      AllocLen = MIN (18u, mCbw.DataTransferLength);
      SendDataIn (AllocLen);
      break;

    case SCSI_MODE_SENSE_6:
      ZeroMem (mDataBuf, 4);
      mDataBuf[0] = 3;
      AllocLen = MIN (4u, mCbw.DataTransferLength);
      SendDataIn (AllocLen);
      break;

    case SCSI_READ_FORMAT_CAPACITIES:
      ZeroMem (mDataBuf, 12);
      mDataBuf[3] = 8;
      PutBe32 (&mDataBuf[4], (UINT32)(mBlk->Media->LastBlock + 1));
      mDataBuf[8] = 0x02; // Formatted media
      mDataBuf[9]  = (UINT8)(mBlk->Media->BlockSize >> 16);
      mDataBuf[10] = (UINT8)(mBlk->Media->BlockSize >> 8);
      mDataBuf[11] = (UINT8)(mBlk->Media->BlockSize);
      AllocLen = MIN (12u, mCbw.DataTransferLength);
      SendDataIn (AllocLen);
      break;

    case SCSI_READ_CAPACITY_10:
      ZeroMem (mDataBuf, 8);
      PutBe32 (&mDataBuf[0], (UINT32)mBlk->Media->LastBlock);
      PutBe32 (&mDataBuf[4], mBlk->Media->BlockSize);
      AllocLen = MIN (8u, mCbw.DataTransferLength);
      SendDataIn (AllocLen);
      break;

    case SCSI_READ_10:
      mLba        = Be32 (&mCbw.Cb[2]);
      mBlocksLeft = Be16 (&mCbw.Cb[7]);
      if (mBlocksLeft == 0) {
        SendCsw (CSW_OK, 0);
      } else {
        StartReadChunk ();
      }
      break;

    case SCSI_WRITE_10:
      mLba        = Be32 (&mCbw.Cb[2]);
      mBlocksLeft = Be16 (&mCbw.Cb[7]);
      if (mBlocksLeft == 0) {
        SendCsw (CSW_OK, 0);
      } else {
        StartWriteChunk ();
      }
      break;

    default:
      SendCsw (CSW_FAILED, mCbw.DataTransferLength);
      break;
  }
}

STATIC VOID
HandleSetup (
  IN EFI_USB_DEVICE_REQUEST  *Req
  )
{
  UINTN  Len;

  // Bulk-Only Mass Storage Reset (0x21 0xFF)
  if ((Req->RequestType == 0x21) && (Req->Request == 0xFF)) {
    Len = 0;
    mIo->Transfer (mIo, 0, EfiUsbEndpointDirectionHostIn, &Len, mEp0Buf);
    return;
  }

  // Get Max LUN (0xA1 0xFE) -> 0 (single LUN)
  if ((Req->RequestType == 0xA1) && (Req->Request == 0xFE)) {
    mEp0Buf[0] = 0;
    Len = 1;
    mIo->Transfer (mIo, 0, EfiUsbEndpointDirectionHostIn, &Len, mEp0Buf);
    return;
  }

  // String descriptors
  if ((Req->RequestType == 0x80) && (Req->Request == USB_REQ_GET_DESCRIPTOR) &&
      ((Req->Value >> 8) == USB_DESC_TYPE_STRING))
  {
    UINT8  Idx = (UINT8)(Req->Value & 0xFF);
    if (Idx == 0) {
      mEp0Buf[0] = 4; mEp0Buf[1] = 3; mEp0Buf[2] = 0x09; mEp0Buf[3] = 0x04;
      Len = MIN ((UINTN)Req->Length, 4u);
    } else {
#ifdef BOARD_I9100
      CONST CHAR16  *Str = (Idx == 1) ? L"Samsung" : (Idx == 2) ? L"GT-I9100 Mass Storage" : L"I9100UMS001";
#else
      CONST CHAR16  *Str = (Idx == 1) ? L"Samsung" : (Idx == 2) ? L"GT-N7000 Mass Storage" : L"N7000UMS001";
#endif
      UINTN         SLen = StrLen (Str);
      UINTN         Total = 2 + SLen * 2;
      mEp0Buf[0] = (UINT8)Total;
      mEp0Buf[1] = 3;
      CopyMem (&mEp0Buf[2], Str, SLen * 2);
      Len = MIN ((UINTN)Req->Length, Total);
    }
    mIo->Transfer (mIo, 0, EfiUsbEndpointDirectionHostIn, &Len, mEp0Buf);
    return;
  }

  {
    BOOLEAN  Stall = TRUE;
    mIo->SetEndpointStallState (mIo, 0, EfiUsbEndpointDirectionHostIn, &Stall);
  }
}

EFI_STATUS
EFIAPI
UefiMain (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS                 Status;
  BOOLEAN                    *UsbLogPause = NULL;
  EFI_USBFN_MESSAGE          Msg;
  EFI_USBFN_MESSAGE_PAYLOAD  Payload;
  UINTN                      Size;
  EFI_INPUT_KEY              Key;
  UINTN                      Ticks = 0;

  Status = FindMicroSdBlockIo (&mBlk);
  if (EFI_ERROR (Status)) {
    Print (L"UsbMassStorage: microSD not found (%r)\r\n", Status);
    gBS->Stall (2000000);
    return Status;
  }

  Status = gBS->LocateProtocol (&gEfiUsbFunctionIoProtocolGuid, NULL, (VOID **)&mIo);
  if (EFI_ERROR (Status)) {
    Print (L"UsbMassStorage: UsbFnIo not found (%r)\r\n", Status);
    gBS->Stall (2000000);
    return Status;
  }

  mDataBuf = AllocatePages (EFI_SIZE_TO_PAGES (UMS_MAX_XFER));
  if (mDataBuf == NULL) {
    return EFI_OUT_OF_RESOURCES;
  }

  // Pause UsbLogDxe if present so it does not steal UsbFnIo events
  if (!EFI_ERROR (gBS->LocateProtocol (&mUsbLogPauseGuid, NULL, (VOID **)&UsbLogPause)) &&
      (UsbLogPause != NULL))
  {
    *UsbLogPause = TRUE;
  }

  mIo->StopController (mIo);
  gBS->Stall (100000);

  Status = mIo->ConfigureEnableEndpoints (mIo, &mDeviceInfo);
  if (!EFI_ERROR (Status)) {
    Status = mIo->StartController (mIo);
  }
  if (EFI_ERROR (Status)) {
    Print (L"UsbMassStorage: USB start failed (%r)\r\n", Status);
    if (UsbLogPause != NULL) {
      *UsbLogPause = FALSE;
    }
    FreePages (mDataBuf, EFI_SIZE_TO_PAGES (UMS_MAX_XFER));
    return Status;
  }

  if (gST->ConOut != NULL) {
    gST->ConOut->ClearScreen (gST->ConOut);
  }
  Print (L"=== USB Mass Storage (microSD) ===\r\n");
  Print (L"Capacity: %lu MiB (%lu blocks)\r\n",
         ((mBlk->Media->LastBlock + 1) * mBlk->Media->BlockSize) / (1024 * 1024),
         mBlk->Media->LastBlock + 1);
  Print (L"Connect USB cable to PC -> /dev/sdX\r\n");
  Print (L"Press POWER (ESC) to safely exit.\r\n\r\n");

  mXferActive = FALSE;
  mState      = UmsStateCbw;

  for (;;) {
    Size = sizeof (Payload);
    if (!EFI_ERROR (mIo->EventHandler (mIo, &Msg, &Size, &Payload)) &&
        (Msg != EfiUsbMsgNone))
    {
      switch (Msg) {
        case EfiUsbMsgBusEventReset:
          mXferActive = FALSE;
          mBlocksLeft = 0;
          mState      = UmsStateCbw;
          break;

        case EfiUsbMsgSetupPacket:
          HandleSetup (&Payload.udr);
          break;

        case EfiUsbMsgEndpointStatusChangedRx:
          if (Payload.utr.EndpointIndex == UMS_EP_NUM) {
            mXferActive = FALSE;
            if (mState == UmsStateCbw) {
              HandleCbw ();
            } else if (mState == UmsStateDataOut) {
              UINTN  Bytes = (UINTN)mChunkBlocks * mBlk->Media->BlockSize;
              Status = mBlk->WriteBlocks (mBlk, mBlk->Media->MediaId, mLba, Bytes, mDataBuf);
              if (EFI_ERROR (Status)) {
                mBlocksLeft = 0;
                SendCsw (CSW_FAILED, mCbw.DataTransferLength);
              } else {
                mWrites     += mChunkBlocks;
                mLba        += mChunkBlocks;
                mBlocksLeft -= mChunkBlocks;
                if (mBlocksLeft > 0) {
                  StartWriteChunk ();
                } else {
                  SendCsw (CSW_OK, 0);
                }
              }
            }
          }
          break;

        case EfiUsbMsgEndpointStatusChangedTx:
          if (Payload.utr.EndpointIndex == UMS_EP_NUM) {
            mXferActive = FALSE;
            if (mState == UmsStateDataIn) {
              if (mBlocksLeft > 0) {
                mLba        += mChunkBlocks;
                mBlocksLeft -= mChunkBlocks;
                if (mBlocksLeft > 0) {
                  StartReadChunk ();
                } else {
                  SendCsw (CSW_OK, 0);
                }
              } else {
                SendCsw (CSW_OK, 0);
              }
            } else if (mState == UmsStateCsw) {
              PostCbw ();
            }
          }
          break;

        default:
          break;
      }
    }

    if (!mXferActive && (mState == UmsStateCbw)) {
      PostCbw ();
    }

    if ((++Ticks % 50000) == 0) {
      if (gST->ConIn != NULL &&
          gST->ConIn->ReadKeyStroke (gST->ConIn, &Key) == EFI_SUCCESS &&
          Key.ScanCode == SCAN_ESC)
      {
        break;
      }
      if (gST->ConOut != NULL) {
        gST->ConOut->SetCursorPosition (gST->ConOut, 0, 6);
        Print (L"Read blocks: %lu   Write blocks: %lu    \r", mReads, mWrites);
      }
    }
  }

  mBlk->FlushBlocks (mBlk);
  mIo->StopController (mIo);
  FreePages (mDataBuf, EFI_SIZE_TO_PAGES (UMS_MAX_XFER));
  if (UsbLogPause != NULL) {
    *UsbLogPause = FALSE;
  }
  return EFI_SUCCESS;
}
