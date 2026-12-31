/*
 * PROJECT:     PawOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     WDI, the Wi-Fi driver interface of Windows 10
 * COPYRIGHT:   Copyright 2026 PawOS contributors
 *
 * A Wi-Fi driver compiled for Windows is held to the names, numbers and
 * layouts here, so they can't be chosen freely. Where they come from:
 *  - Microsoft's documentation (learn.microsoft.com, "WDI miniport driver
 *    design guide", dot11wdi.h and wditypes.hpp reference): the messages, the
 *    functions, their arguments, the numbers of most TLVs;
 *  - the headers and the message model Microsoft shows publicly
 *    (github.com/microsoft/wdkmetadata, generation/WDK/IdlHeaders/km): the
 *    numbers the documentation leaves out (commands, indications, algorithms,
 *    NDIS object types, versions) and the inner layout of TLVs. Those files
 *    stay under Microsoft's own terms, nothing was copied from them but such
 *    facts.
 * The text of this file is our own.
 */

#ifndef _DOT11WDI_H_
#define _DOT11WDI_H_

#include <windot11.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==== Messages ==========================================================
 *
 * To the card a message travels as an NDIS OID request of the type "method",
 * from the card as an NDIS status indication. Both begin with a
 * WDI_MESSAGE_HEADER, and TLVs follow (type, length, value).
 */

#define WDI_OID_PREFIX                      0xE4400000U
#define WDI_INDICATION_PREFIX               0x40050000U
#define WDI_DEFINE_OID(Id)                  (WDI_OID_PREFIX | (Id))
#define WDI_DEFINE_INDICATION(Id)           ((NDIS_STATUS)(WDI_INDICATION_PREFIX | (Id)))

/* Tasks: they are started, and an indication says when they are over */
#define WDI_TASK_OPEN                                       1
#define WDI_TASK_CLOSE                                      2
#define WDI_TASK_SCAN                                       4
#define WDI_TASK_CONNECT                                    6
#define WDI_TASK_DOT11_RESET                                7
#define WDI_TASK_DISCONNECT                                 8
#define WDI_TASK_SET_RADIO_STATE                            11
#define WDI_TASK_CREATE_PORT                                12
#define WDI_TASK_DELETE_PORT                                13
#define WDI_ABORT_TASK                                      75
#define WDI_TASK_CHANGE_OPERATION_MODE                      90
#define WDI_TASK_ROAM                                       100

/* Properties: done when the request completes */
#define WDI_SET_POWER_STATE                                 19
#define WDI_SET_PRIVACY_EXEMPTION_LIST                      28
#define WDI_SET_ADD_CIPHER_KEYS                             29
#define WDI_SET_DELETE_CIPHER_KEYS                          30
#define WDI_SET_DEFAULT_KEY_ID                              31
#define WDI_SET_CONNECTION_QUALITY                          32
#define WDI_GET_STATISTICS                                  34
#define WDI_SET_RECEIVE_PACKET_FILTER                       36
#define WDI_GET_ADAPTER_CAPABILITIES                        37
#define WDI_GET_BSS_ENTRY_LIST                              47
#define WDI_SET_MULTICAST_LIST                              81
#define WDI_SET_ADAPTER_CONFIGURATION                       85
#define WDI_SET_FLUSH_BSS_ENTRY                             97
#define WDI_SET_ASSOCIATION_PARAMETERS                      99

/* Indications */
#define WDI_INDICATION_DISCONNECT_COMPLETE                  21
#define WDI_INDICATION_SET_RADIO_STATE_COMPLETE             22
#define WDI_INDICATION_DISASSOCIATION                       51
#define WDI_INDICATION_ROAMING_NEEDED                       52
#define WDI_INDICATION_LINK_STATE_CHANGE                    53
#define WDI_INDICATION_TKIP_MIC_FAILURE                     59
#define WDI_INDICATION_SCAN_COMPLETE                        60
#define WDI_INDICATION_BSS_ENTRY_LIST                       62
#define WDI_INDICATION_DOT11_RESET_COMPLETE                 63
#define WDI_INDICATION_CONNECT_COMPLETE                     64
#define WDI_INDICATION_RADIO_STATUS                         67
#define WDI_INDICATION_CREATE_PORT_COMPLETE                 68
#define WDI_INDICATION_DELETE_PORT_COMPLETE                 69
#define WDI_INDICATION_ASSOCIATION_RESULT                   76
#define WDI_INDICATION_CHANGE_OPERATION_MODE_COMPLETE       91
#define WDI_INDICATION_OPEN_COMPLETE                        95
#define WDI_INDICATION_CLOSE_COMPLETE                       96
#define WDI_INDICATION_ASSOCIATION_PARAMETERS_REQUEST       98
#define WDI_INDICATION_ROAM_COMPLETE                        101
#define WDI_INDICATION_FIRMWARE_STALLED                     121

typedef UINT16 WDI_PORT_ID;

#define WDI_PORT_ID_ADAPTER                 ((WDI_PORT_ID)0xFFFF)
#define WDI_TRANSACTION_ID_UNSOLICIT        0

typedef struct _WDI_MAC_ADDRESS
{
    UINT8 Address[6];
} WDI_MAC_ADDRESS, *PWDI_MAC_ADDRESS;

typedef struct _WDI_MESSAGE_HEADER
{
    WDI_PORT_ID PortId;
    UINT16      Reserved;
    NDIS_STATUS Status;
    UINT32      TransactionId;
    UINT32      IhvSpecificId;
} WDI_MESSAGE_HEADER, *PWDI_MESSAGE_HEADER;

/* ==== TLVs ============================================================== */

#define WDI_TLV_BSSID                               0x02
#define WDI_TLV_CHANNEL_LIST                        0x04
#define WDI_TLV_VENDOR_SPECIFIC_IE                  0x05
#define WDI_TLV_SCAN_MODE                           0x06
#define WDI_TLV_SCAN_DWELL_TIME                     0x07
#define WDI_TLV_BSS_ENTRY                           0x08
#define WDI_TLV_PROBE_RESPONSE_FRAME                0x09
#define WDI_TLV_BEACON_FRAME                        0x0A
#define WDI_TLV_BSS_ENTRY_SIGNAL_INFO               0x0B
#define WDI_TLV_BSS_ENTRY_DEVICE_CONTEXT            0x0D
#define WDI_TLV_COMMUNICATION_CAPABILITIES          0x0E
#define WDI_TLV_INTERFACE_CAPABILITIES              0x0F
#define WDI_TLV_STATION_CAPABILITIES                0x11
#define WDI_TLV_UNICAST_ALGORITHM_LIST              0x13
#define WDI_TLV_MULTICAST_DATA_ALGORITHM_LIST       0x14
#define WDI_TLV_MULTICAST_MGMT_ALGORITHM_LIST       0x15
#define WDI_TLV_PHY_TYPE_LIST                       0x19
#define WDI_TLV_BAND_CAPABILITIES                   0x1A
#define WDI_TLV_COMMUNICATION_CONFIGURATION_ATTRIBUTES 0x20
#define WDI_TLV_INTERFACE_ATTRIBUTES                0x21
#define WDI_TLV_STATION_ATTRIBUTES                  0x22
#define WDI_TLV_BAND_INFO                           0x27
#define WDI_TLV_CREATE_PORT_PARAMETERS              0x28
#define WDI_TLV_PORT_ATTRIBUTES                     0x29
#define WDI_TLV_DELETE_PORT_PARAMETERS              0x2A
#define WDI_TLV_BAND_CHANNEL                        0x2C
#define WDI_TLV_ASSOCIATION_RESULT_PARAMETERS       0x2D
#define WDI_TLV_ASSOCIATION_REQUEST_FRAME           0x2E
#define WDI_TLV_ASSOCIATION_RESPONSE_FRAME          0x2F
#define WDI_TLV_BEACON_PROBE_RESPONSE               0x30
#define WDI_TLV_CONNECT_PARAMETERS                  0x33
#define WDI_TLV_CONNECT_BSS_ENTRY                   0x34
#define WDI_TLV_ASSOCIATION_RESULT                  0x35
#define WDI_TLV_DISCONNECT_PARAMETERS               0x36
#define WDI_TLV_BANDID                              0x39
#define WDI_TLV_BSS_ENTRY_CHANNEL_INFO              0x3A
#define WDI_TLV_SSID                                0x3B
#define WDI_TLV_AUTH_ALGO_LIST                      0x3C
#define WDI_TLV_MULTICAST_CIPHER_ALGO_LIST          0x3D
#define WDI_TLV_UNICAST_CIPHER_ALGO_LIST            0x3E
#define WDI_TLV_CONNECTION_SETTINGS                 0x3F
#define WDI_TLV_EXTRA_ASSOCIATION_REQUEST_IES       0x40
#define WDI_TLV_CHANNEL_INFO_LIST                   0x41
#define WDI_TLV_PACKET_FILTER_PARAMETERS            0x47
#define WDI_TLV_PRIVACY_EXEMPTION_ENTRY             0x48
#define WDI_TLV_CIPHER_KEY_TKIP_KEY                 0x49
#define WDI_TLV_CIPHER_KEY_TKIP_MIC                 0x4A
#define WDI_TLV_CIPHER_KEY_TKIP_INFO                0x4B
#define WDI_TLV_PEER_MAC_ADDRESS                    0x4C
#define WDI_TLV_CIPHER_KEY_ID                       0x4D
#define WDI_TLV_CIPHER_KEY_TYPE_INFO                0x4E
#define WDI_TLV_CIPHER_KEY_RECEIVE_SEQUENCE_COUNT   0x4F
#define WDI_TLV_CIPHER_KEY_CCMP_KEY                 0x50
#define WDI_TLV_CIPHER_KEY_BIP_KEY                  0x51
#define WDI_TLV_SET_CIPHER_KEY_INFO                 0x52
#define WDI_TLV_DELETE_CIPHER_KEY_INFO              0x53
#define WDI_TLV_DEFAULT_TX_KEY_ID_PARAMETERS        0x54
#define WDI_TLV_ROAMING_NEEDED_PARAMETERS           0x55
#define WDI_TLV_LINK_STATE_CHANGE_PARAMETERS        0x56
#define WDI_TLV_MULTICAST_LIST                      0x6A
#define WDI_TLV_OPERATION_MODE                      0x95
#define WDI_TLV_CONFIGURED_MAC_ADDRESS              0x99
#define WDI_TLV_RADIO_STATE_PARAMETERS              0xA0
#define WDI_TLV_RADIO_STATE                         0xA1
#define WDI_TLV_DOT11_RESET_PARAMETERS              0xA2
#define WDI_TLV_DATAPATH_ATTRIBUTES                 0xB8
#define WDI_TLV_DATAPATH_CAPABILITIES               0xB9
#define WDI_TLV_DISASSOCIATION_INDICATION_PARAMETERS 0xBC
#define WDI_TLV_LINK_QUALITY_BAR_MAP                0xD8
#define WDI_TLV_PLDR_SUPPORT                        0x11A

typedef UINT32 WDI_AUTH_ALGORITHM;
#define WDI_AUTH_ALGO_80211_OPEN            1
#define WDI_AUTH_ALGO_80211_SHARED_KEY      2
#define WDI_AUTH_ALGO_WPA                   3
#define WDI_AUTH_ALGO_WPA_PSK               4
#define WDI_AUTH_ALGO_RSNA                  6
#define WDI_AUTH_ALGO_RSNA_PSK              7
#define WDI_AUTH_ALGO_WPA3_SAE              9

typedef UINT32 WDI_CIPHER_ALGORITHM;
#define WDI_CIPHER_ALGO_NONE                0x00
#define WDI_CIPHER_ALGO_WEP40               0x01
#define WDI_CIPHER_ALGO_TKIP                0x02
#define WDI_CIPHER_ALGO_CCMP                0x04
#define WDI_CIPHER_ALGO_WEP104              0x05
#define WDI_CIPHER_ALGO_BIP                 0x06
#define WDI_CIPHER_ALGO_WEP                 0x101

#define WDI_CIPHER_KEY_DIRECTION_BOTH       3

#define WDI_CIPHER_KEY_TYPE_PAIRWISE_KEY    1
#define WDI_CIPHER_KEY_TYPE_GROUP_KEY       2

#define WDI_SCAN_TYPE_ACTIVE_ONLY           1
#define WDI_SCAN_TYPE_PASSIVE_ONLY          2
#define WDI_SCAN_TYPE_AUTO                  3

#define WDI_SCAN_TRIGGER_MANUAL             1

#define WDI_PACKET_FILTER_DIRECTED          0x00000001
#define WDI_PACKET_FILTER_MULTICAST         0x00000002
#define WDI_PACKET_FILTER_ALL_MULTICAST     0x00000004
#define WDI_PACKET_FILTER_BROADCAST         0x00000008

#define WDI_ASSOC_STATUS_SUCCESS            0
#define WDI_ASSOC_STATUS_FAILURE            1
#define WDI_ASSOC_STATUS_DISASSOCIATED_BY_HOST 7
#define WDI_ASSOC_STATUS_ROAMING_BETTER_AP_FOUND 10
#define WDI_ASSOC_STATUS_ROAMING_LOW_LINK_QUALITY 15
#define WDI_ASSOC_STATUS_PEER_DEAUTHENTICATED 13

typedef enum _WDI_OPERATION_MODE
{
    WDI_OPERATION_MODE_STA = 0x01,
    WDI_OPERATION_MODE_P2P_DEVICE = 0x08,
    WDI_OPERATION_MODE_P2P_CLIENT = 0x10,
    WDI_OPERATION_MODE_P2P_GO = 0x20
} WDI_OPERATION_MODE;

/* ==== The path of the packets ============================================ */

typedef UINT16 WDI_FRAME_ID;
typedef UINT16 WDI_PEER_ID;
typedef UINT8 WDI_EXTENDED_TID;     /* 0-15 802.11, 16 no QoS, 17-24 the driver's own */

#define WDI_PEER_ANY                        ((WDI_PEER_ID)0xFFFF)
#define WDI_PORT_ANY                        ((WDI_PORT_ID)0xFFFF)
#define WDI_EXT_TID_NON_QOS                 ((WDI_EXTENDED_TID)16)
#define WDI_EXT_TID_UNKNOWN                 ((WDI_EXTENDED_TID)31)
#define WDI_QUANTUM_INVALID                 0xFFFFFFFF
#define WDI_TX_MAX_FRAME_COUNT_INVALID      0xFF
#define WDI_TX_CREDIT_INVALID               0xFFFF

typedef enum _WDI_TXRX_PEER_QOS_CAPS
{
    WDI_TXRX_PeerCfgQosNone = 0,
    WDI_TXRX_PeerCfgQosCapable = 1,
    WDI_TXRX_PeerCfgUapsdTids = 2
} WDI_TXRX_PEER_QOS_CAPS;

typedef struct _WDI_TXRX_PEER_CFG
{
    WDI_TXRX_PEER_QOS_CAPS PeerQoSConfig;
} WDI_TXRX_PEER_CFG, *PWDI_TXRX_PEER_CFG;

typedef enum _WDI_INTERCONNECT_TYPE
{
    WDI_INTERCONNECT_MEMORY_MAPPED = 0,
    WDI_INTERCONNECT_MESSAGE_BASED = 1,
    WDI_INTERCONNECT_UNKNOWN = 0xFF
} WDI_INTERCONNECT_TYPE;

typedef enum _WDI_FRAME_PAYLOAD_TYPE
{
    WDI_FRAME_MSDU = 0,
    WDI_FRAME_MSDU_FRAGMENT = 1
} WDI_FRAME_PAYLOAD_TYPE;

typedef union _WDI_TXRX_MPDU_PN
{
    UINT32 Pn24;
    UINT64 Pn48;
    UINT64 Pn128[2];
} WDI_TXRX_MPDU_PN;

typedef enum _WDI_RX_THROTTLE_LEVEL
{
    WDI_RxThrottleLevelNone = 0x0,
    WDI_RxThrottleLevelMedium = 0x1,
    WDI_RxThrottleLevelAggressive = 0x2,
    WDI_RxThrottleLevelMax = 0xF
} WDI_RX_THROTTLE_LEVEL;

typedef enum _WDI_TX_FRAME_STATUS
{
    WDI_TxFrameStatus_Ok = 0,
    WDI_TxFrameStatus_Discard,
    WDI_TxFrameStatus_NoAck,
    WDI_TxFrameStatus_TransferCancelled,
    WDI_TxFrameStatus_SendCancelled,
    WDI_TxFrameStatus_SendPostponed,
    WDI_TxFrameStatus_TransferFailed = 128
} WDI_TX_FRAME_STATUS;

typedef struct _WDI_TX_COMPLETE_DATA
{
    UINT16           SeqCtl;
    UINT8            PnLength;
    UINT8            RetryCount;
    UINT16           wPad;
    WDI_TXRX_MPDU_PN MpduPN;
    UINT64           ReplayIHVReserved0;
    UINT64           ReplayIHVReserved1;
} WDI_TX_COMPLETE_DATA, *PWDI_TX_COMPLETE_DATA;

typedef enum _WDI_EXEMPTION_ACTION_TYPE
{
    WDI_EXEMPT_NO_EXEMPTION = 0,
    WDI_EXEMPT_ALWAYS = 1,
    WDI_EXEMPT_ON_KEY_MAPPING_KEY_UNAVAILABLE = 2
} WDI_EXEMPTION_ACTION_TYPE;

/* A mask: a queue moves again when every reason has been taken back */
typedef UINT32 WDI_TX_PAUSE_REASON;
#define WDI_TX_PAUSE_REASON_CREDIT          0x00000001
#define WDI_TX_PAUSE_REASON_PEER_CREATE     0x00000002
#define WDI_TX_PAUSE_REASON_PS              0x00000004

typedef UINT32 WDI_RX_INDICATION_LEVEL;
#define WDI_RX_INDICATION_DISPATCH_GENERAL      0
#define WDI_RX_INDICATION_DISPATCH_FIRST_OF_DPC 1
#define WDI_RX_INDICATION_FROM_RX_RESUME_FRAMES 2
#define WDI_RX_INDICATION_PASSIVE               3
#define WDI_RX_INDICATION_FLAG_RESOURCES        0x80000000

typedef struct _WDI_TXRX_TARGET_CAPABILITIES
{
    WDI_INTERCONNECT_TYPE InterconnectType;
    struct
    {
        BOOLEAN TargetPriorityQueueing;
        UINT16  MaxScatterGatherElementsPerFrame;
        BOOLEAN ExplicitSendCompleteFlagRequired;
        UINT8   bPad;
        UINT16  MinEffectiveSize;
        UINT16  FrameSizeGranularity;
    } TransmitCapabilities;
    struct
    {
        BOOLEAN RxTxForwarding;
        UINT32  MaxThroughput;
    } ReceiveCapabilities;
} WDI_TXRX_CAPABILITIES, *PWDI_TXRX_CAPABILITIES;

typedef struct _WDI_TXRX_PARAMETERS
{
    WDI_TXRX_CAPABILITIES TxRxCapabilities;
} WDI_TXRX_PARAMETERS, *PWDI_TXRX_PARAMETERS;

typedef struct _WDI_TXRX_TARGET_CONFIGURATION
{
    WDI_TXRX_PARAMETERS TxRxParams;
    UINT8               MaxNumPorts;
    UINT8               MaxNumPeers;
} WDI_TXRX_TARGET_CONFIGURATION, *PWDI_TXRX_TARGET_CONFIGURATION;

typedef struct _TAL_TXRX_PARAMETERS
{
    UINT16 MaxOutstandingTransfers;
} TAL_TXRX_PARAMETERS, *PTAL_TXRX_PARAMETERS;

typedef struct _WDI_TX_METADATA
{
    WDI_PORT_ID               PortID;
    WDI_PEER_ID               PeerID;
    WDI_EXTENDED_TID          ExTID;
    BOOLEAN                   IsUnicast;
    BOOLEAN                   bAllowLegacyRates;
    UINT16                    Ethertype;
    BOOLEAN                   bTxCompleteRequired;
    UINT8                     PnLength;
    UINT16                    TxCost;
    WDI_EXEMPTION_ACTION_TYPE ExemptionAction;
    WDI_TXRX_MPDU_PN          MpduPn;
    UINT64                    ReplayIHVReserved0;
    UINT64                    ReplayIHVReserved1;
    UINT16                    SeqCtl;
    UINT16                    wPad;
} WDI_TX_METADATA, *PWDI_TX_METADATA;

typedef struct _WDI_RX_METADATA
{
    WDI_FRAME_PAYLOAD_TYPE PayloadType;
} WDI_RX_METADATA, *PWDI_RX_METADATA;

/* Found through MiniportReserved[0] of every NET_BUFFER_LIST on this path.
 * MiniportReserved[1] is the driver's. */
typedef struct _WDI_FRAME_METADATA
{
    LIST_ENTRY       Linkage;
    PNET_BUFFER_LIST pNBL;
    WDI_FRAME_ID     FrameID;
    UINT16           wPad;
#ifdef _WIN64
    UINT32           dPad;
#endif
    union
    {
        WDI_TX_METADATA txMetaData;
        WDI_RX_METADATA rxMetaData;
    } u;
} WDI_FRAME_METADATA, *PWDI_FRAME_METADATA;

typedef NDIS_HANDLE TAL_TXRX_HANDLE, *PTAL_TXRX_HANDLE;

/* From here on nothing is aligned: in the two tables of functions below,
 * the first pointer comes right behind a header of 4 bytes. */
#include <pshpack1.h>

/* The driver's part */
typedef VOID (NTAPI *MINIPORT_WDI_TX_ABORT_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, NDIS_STATUS *Status);
typedef VOID (NTAPI *MINIPORT_WDI_TX_TARGET_DESC_INIT_HANDLER)(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl, NDIS_STATUS *Status);
typedef VOID (NTAPI *MINIPORT_WDI_TX_TARGET_DESC_DEINIT_HANDLER)(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl);
typedef VOID (NTAPI *MINIPORT_WDI_TX_DATA_SEND_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, WDI_EXTENDED_TID ExTid, UINT16 NumQueueFrames, UINT32 NumActiveFrames, BOOLEAN bRobustnessFlag);
typedef MINIPORT_WDI_TX_DATA_SEND_HANDLER MINIPORT_WDI_TX_TAL_SEND_HANDLER;
typedef VOID (NTAPI *MINIPORT_WDI_TX_TAL_SEND_COMPLETE_HANDLER)(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl, WDI_TX_FRAME_STATUS TxFrameStatus);
typedef VOID (NTAPI *MINIPORT_WDI_TX_TAL_QUEUE_IN_ORDER_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PEER_ID PeerId, UINT32 ExTidBitmask);
typedef VOID (NTAPI *MINIPORT_WDI_TX_PEER_BACKLOG_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, BOOLEAN bBacklogged);
typedef VOID (NTAPI *MINIPORT_WDI_TX_SUSPECT_FRAME_LIST_ABORT_HANDLER)(TAL_TXRX_HANDLE Tal, UINT64 SuspectFrameContext, UINT16 NumSuspectFrames, PNET_BUFFER_LIST *SuspectFrameList);

typedef VOID (NTAPI *MINIPORT_WDI_RX_STOP_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, NDIS_STATUS *Status);
typedef VOID (NTAPI *MINIPORT_WDI_RX_FLUSH_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId);
typedef VOID (NTAPI *MINIPORT_WDI_RX_RESTART_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId);
typedef VOID (NTAPI *MINIPORT_WDI_RX_GET_MPDUS_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PEER_ID PeerId, WDI_EXTENDED_TID ExTid, PNET_BUFFER_LIST *Nbl);
typedef VOID (NTAPI *MINIPORT_WDI_RX_RETURN_FRAMES_HANDLER)(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl);
typedef VOID (NTAPI *MINIPORT_WDI_RX_RESUME_HANDLER)(TAL_TXRX_HANDLE Tal);
typedef VOID (NTAPI *MINIPORT_WDI_RX_THROTTLE_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_RX_THROTTLE_LEVEL RxThrottleLevel);
typedef VOID (NTAPI *MINIPORT_WDI_RX_PPDU_RSSI_HANDLER)(TAL_TXRX_HANDLE Tal, PNET_BUFFER_LIST Nbl, UINT8 *Rssi);

typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_TAL_TXRX_START_HANDLER)(TAL_TXRX_HANDLE Tal, PWDI_TXRX_TARGET_CONFIGURATION Configuration, PTAL_TXRX_PARAMETERS Parameters);
typedef VOID (NTAPI *MINIPORT_WDI_TAL_TXRX_STOP_HANDLER)(TAL_TXRX_HANDLE Tal);
typedef VOID (NTAPI *MINIPORT_WDI_TAL_TXRX_ADD_PORT_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_OPERATION_MODE OpMode);
typedef VOID (NTAPI *MINIPORT_WDI_TAL_TXRX_DELETE_PORT_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId);
typedef VOID (NTAPI *MINIPORT_WDI_TAL_TXRX_SET_PORT_OPMODE_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_OPERATION_MODE OpMode);
typedef VOID (NTAPI *MINIPORT_WDI_TAL_TXRX_RESET_PORT_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId);
typedef VOID (NTAPI *MINIPORT_WDI_TAL_TXRX_PEER_CONFIG_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, PWDI_TXRX_PEER_CFG PeerCfg);
typedef VOID (NTAPI *MINIPORT_WDI_TAL_TXRX_PEER_DELETE_CONFIRM_HANDLER)(TAL_TXRX_HANDLE Tal, WDI_PORT_ID PortId, WDI_PEER_ID PeerId);

/* The system's part */
typedef VOID (NTAPI *NDIS_WDI_TX_DEQUEUE_IND_HANDLER)(NDIS_HANDLE Path, UINT32 Quantum, UINT8 MaxNumFrames, UINT16 Credit, PNET_BUFFER_LIST *Nbl);
typedef VOID (NTAPI *NDIS_WDI_TX_TRANSFER_COMPLETE_IND_HANDLER)(NDIS_HANDLE Path, WDI_TX_FRAME_STATUS TxFrameStatus, PNET_BUFFER_LIST Nbl);
typedef VOID (NTAPI *NDIS_WDI_TX_SEND_COMPLETE_IND_HANDLER)(NDIS_HANDLE Path, WDI_TX_FRAME_STATUS TxFrameStatus, UINT16 NumCompletedSends, WDI_FRAME_ID *FrameIdList, WDI_TX_COMPLETE_DATA *CompleteList);
typedef VOID (NTAPI *NDIS_WDI_TX_QUERY_RA_TID_STATE_HANDLER)(NDIS_HANDLE Path, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, WDI_EXTENDED_TID ExTid, NDIS_STATUS *Status, PUINT16 QueueLength);
typedef VOID (NTAPI *NDIS_WDI_TX_SEND_PAUSE_IND_HANDLER)(NDIS_HANDLE Path, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, UINT32 ExTidBitmask, WDI_TX_PAUSE_REASON Reason);
typedef NDIS_WDI_TX_SEND_PAUSE_IND_HANDLER NDIS_WDI_TX_SEND_RESTART_IND_HANDLER;
typedef VOID (NTAPI *NDIS_WDI_TX_RELEASE_FRAMES_IND_HANDLER)(NDIS_HANDLE Path, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, UINT32 ExTidBitmask, UINT8 MaxNumFrames, UINT16 Credit, PNET_BUFFER_LIST *Nbl);
typedef VOID (NTAPI *NDIS_WDI_TX_INJECT_FRAME_IND_HANDLER)(NDIS_HANDLE Path, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, WDI_EXTENDED_TID ExTid, PNET_BUFFER_LIST Nbl, BOOLEAN bIsUnicast, BOOLEAN bUseLegacyRates, UINT16 Ethertype, WDI_EXEMPTION_ACTION_TYPE ExemptionAction);
typedef VOID (NTAPI *NDIS_WDI_TX_ABORT_CONFIRM_HANDLER)(NDIS_HANDLE Path);
typedef VOID (NTAPI *NDIS_WDI_RX_INORDER_DATA_IND_HANDLER)(NDIS_HANDLE Path, WDI_RX_INDICATION_LEVEL Level, WDI_PEER_ID PeerId, WDI_EXTENDED_TID ExTid, PNDIS_RECEIVE_THROTTLE_PARAMETERS Throttle, NDIS_STATUS *Status);
typedef VOID (NTAPI *NDIS_WDI_RX_STOP_CONFIRM_HANDLER)(NDIS_HANDLE Path);
typedef VOID (NTAPI *NDIS_WDI_RX_FLUSH_CONFIRM_HANDLER)(NDIS_HANDLE Path);
typedef VOID (NTAPI *NDIS_WDI_PEER_CREATE_IND_HANDLER)(NDIS_HANDLE Path, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, WDI_MAC_ADDRESS PeerAddr);
typedef VOID (NTAPI *NDIS_WDI_PEER_DELETE_IND_HANDLER)(NDIS_HANDLE Path, WDI_PORT_ID PortId, WDI_PEER_ID PeerId, NDIS_STATUS *Status);
typedef PWDI_FRAME_METADATA (NTAPI *NDIS_WDI_ALLOCATE_WDI_FRAME_METADATA_HANDLER)(NDIS_HANDLE Path);
typedef VOID (NTAPI *NDIS_WDI_FREE_WDI_FRAME_METADATA_HANDLER)(NDIS_HANDLE Path, PWDI_FRAME_METADATA MetaData);
typedef VOID (NTAPI *NDIS_WDI_TX_QUERY_SUSPECT_FRAME_COMPLETE_STATUS_HANDLER)(NDIS_HANDLE Path, UINT64 SuspectFrameContext, PNET_BUFFER_LIST Nbl, BOOLEAN *TransferCompleteNeeded, BOOLEAN *SendCompleteNeeded, NDIS_STATUS *Status);

#define NDIS_OBJECT_TYPE_WDI_DATA_API                       0xC2
#define NDIS_OBJECT_TYPE_WDI_DATA_API_REVISION_1            1
#define NDIS_OBJECT_TYPE_WDI_DATA_API_REVISION_2            2

typedef struct _NDIS_WDI_DATA_API
{
    NDIS_OBJECT_HEADER                                      Header;
    NDIS_WDI_TX_DEQUEUE_IND_HANDLER                         TxDequeueIndication;
    NDIS_WDI_TX_TRANSFER_COMPLETE_IND_HANDLER               TxTransferCompleteIndication;
    NDIS_WDI_TX_SEND_COMPLETE_IND_HANDLER                   TxSendCompleteIndication;
    NDIS_WDI_TX_QUERY_RA_TID_STATE_HANDLER                  TxQueryRATIDState;
    NDIS_WDI_TX_SEND_PAUSE_IND_HANDLER                      TxSendPauseIndication;
    NDIS_WDI_TX_SEND_RESTART_IND_HANDLER                    TxSendRestartIndication;
    NDIS_WDI_TX_RELEASE_FRAMES_IND_HANDLER                  TxReleaseFrameIndication;
    NDIS_WDI_TX_INJECT_FRAME_IND_HANDLER                    TxInjectFrameIndication;
    NDIS_WDI_TX_ABORT_CONFIRM_HANDLER                       TxAbortConfirm;
    NDIS_WDI_RX_INORDER_DATA_IND_HANDLER                    RxInorderDataIndication;
    NDIS_WDI_RX_STOP_CONFIRM_HANDLER                        RxStopConfirm;
    NDIS_WDI_RX_FLUSH_CONFIRM_HANDLER                       RxFlushConfirm;
    NDIS_WDI_PEER_CREATE_IND_HANDLER                        PeerCreateIndication;
    NDIS_WDI_PEER_DELETE_IND_HANDLER                        PeerDeleteIndication;
    NDIS_WDI_ALLOCATE_WDI_FRAME_METADATA_HANDLER            AllocateWiFiFrameMetaData;
    NDIS_WDI_FREE_WDI_FRAME_METADATA_HANDLER                FreeWiFiFrameMetaData;
    /* Revision 2 */
    NDIS_WDI_TX_QUERY_SUSPECT_FRAME_COMPLETE_STATUS_HANDLER TxQuerySuspectFrameCompleteStatus;
} NDIS_WDI_DATA_API, *PNDIS_WDI_DATA_API;

#define NDIS_SIZEOF_WDI_DATA_API_REVISION_1 \
    RTL_SIZEOF_THROUGH_FIELD(NDIS_WDI_DATA_API, FreeWiFiFrameMetaData)
#define NDIS_SIZEOF_WDI_DATA_API_REVISION_2 \
    RTL_SIZEOF_THROUGH_FIELD(NDIS_WDI_DATA_API, TxQuerySuspectFrameCompleteStatus)

#define NDIS_OBJECT_TYPE_MINIPORT_WDI_DATA_HANDLERS             0xC1
#define NDIS_OBJECT_TYPE_MINIPORT_WDI_DATA_HANDLERS_REVISION_1  1
#define NDIS_OBJECT_TYPE_MINIPORT_WDI_DATA_HANDLERS_REVISION_2  2

typedef struct _NDIS_MINIPORT_WDI_DATA_HANDLERS
{
    NDIS_OBJECT_HEADER                                Header;
    MINIPORT_WDI_TX_ABORT_HANDLER                     TxAbortHandler;
    MINIPORT_WDI_TX_TARGET_DESC_INIT_HANDLER          TxTargetDescInitHandler;
    MINIPORT_WDI_TX_TARGET_DESC_DEINIT_HANDLER        TxTargetDescDeInitHandler;
    MINIPORT_WDI_TX_DATA_SEND_HANDLER                 TxDataSendHandler;
    MINIPORT_WDI_TX_TAL_SEND_HANDLER                  TxTalSendHandler;
    MINIPORT_WDI_TX_TAL_SEND_COMPLETE_HANDLER         TxTalSendCompleteHandler;
    MINIPORT_WDI_TX_TAL_QUEUE_IN_ORDER_HANDLER        TxTalQueueInOrderHandler;
    MINIPORT_WDI_TX_PEER_BACKLOG_HANDLER              TxPeerBacklogHandler;
    MINIPORT_WDI_RX_STOP_HANDLER                      RxStopHandler;
    MINIPORT_WDI_RX_FLUSH_HANDLER                     RxFlushHandler;
    MINIPORT_WDI_RX_RESTART_HANDLER                   RxRestartHandler;
    MINIPORT_WDI_RX_GET_MPDUS_HANDLER                 RxGetMpdusHandler;
    MINIPORT_WDI_RX_RETURN_FRAMES_HANDLER             RxReturnFramesHandler;
    MINIPORT_WDI_RX_RESUME_HANDLER                    RxResumeHandler;
    MINIPORT_WDI_RX_THROTTLE_HANDLER                  RxThrottleHandler;
    MINIPORT_WDI_RX_PPDU_RSSI_HANDLER                 RxPpduRssiHandler;
    MINIPORT_WDI_TAL_TXRX_START_HANDLER               TalTxRxStartHandler;
    MINIPORT_WDI_TAL_TXRX_STOP_HANDLER                TalTxRxStopHandler;
    MINIPORT_WDI_TAL_TXRX_ADD_PORT_HANDLER            TalTxRxAddPortHandler;
    MINIPORT_WDI_TAL_TXRX_DELETE_PORT_HANDLER         TalTxRxDeletePortHandler;
    MINIPORT_WDI_TAL_TXRX_SET_PORT_OPMODE_HANDLER     TalTxRxSetPortOpModeHandler;
    MINIPORT_WDI_TAL_TXRX_RESET_PORT_HANDLER          TalTxRxResetPortHandler;
    MINIPORT_WDI_TAL_TXRX_PEER_CONFIG_HANDLER         TalTxRxPeerConfigHandler;
    MINIPORT_WDI_TAL_TXRX_PEER_DELETE_CONFIRM_HANDLER TalTxRxPeerDeleteConfirmHandler;
    /* Revision 2 */
    MINIPORT_WDI_TX_SUSPECT_FRAME_LIST_ABORT_HANDLER  TxSuspectFrameAbortHandler;
} NDIS_MINIPORT_WDI_DATA_HANDLERS, *PNDIS_MINIPORT_WDI_DATA_HANDLERS;

#define NDIS_SIZEOF_MINIPORT_WDI_DATA_HANDLERS_REVISION_1 \
    RTL_SIZEOF_THROUGH_FIELD(NDIS_MINIPORT_WDI_DATA_HANDLERS, TalTxRxPeerDeleteConfirmHandler)
#define NDIS_SIZEOF_MINIPORT_WDI_DATA_HANDLERS_REVISION_2 \
    RTL_SIZEOF_THROUGH_FIELD(NDIS_MINIPORT_WDI_DATA_HANDLERS, TxSuspectFrameAbortHandler)

typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_TAL_TXRX_INITIALIZE_HANDLER)(NDIS_HANDLE MiniportAdapterContext, NDIS_HANDLE Path, PNDIS_WDI_DATA_API Api, PTAL_TXRX_HANDLE Tal, PNDIS_MINIPORT_WDI_DATA_HANDLERS Handlers, UINT32 *FrameMetadataExtraSpace);
typedef VOID (NTAPI *MINIPORT_WDI_TAL_TXRX_DEINITIALIZE_HANDLER)(TAL_TXRX_HANDLE Tal);

/* ==== Registration, start and stop ======================================= */

typedef VOID (NTAPI *NDIS_WDI_OPEN_ADAPTER_COMPLETE_HANDLER)(NDIS_HANDLE MiniportAdapterHandle, NDIS_STATUS CompletionStatus);
typedef VOID (NTAPI *NDIS_WDI_CLOSE_ADAPTER_COMPLETE_HANDLER)(NDIS_HANDLE MiniportAdapterHandle, NDIS_STATUS CompletionStatus);
typedef VOID (NTAPI *NDIS_WDI_IDLE_NOTIFICATION_CONFIRM_HANDLER)(NDIS_HANDLE MiniportAdapterHandle, NDIS_DEVICE_POWER_STATE DeviceIdlePowerState);
typedef VOID (NTAPI *NDIS_WDI_IDLE_NOTIFICATION_COMPLETE_HANDLER)(NDIS_HANDLE MiniportAdapterHandle);

#define NDIS_OBJECT_TYPE_WDI_INIT_PARAMETERS                0xC3
#define NDIS_OBJECT_TYPE_WDI_INIT_PARAMETERS_REVISION_1     1

typedef struct _NDIS_WDI_INIT_PARAMETERS
{
    NDIS_OBJECT_HEADER                          Header;
    ULONG                                       WdiVersion;
    NDIS_WDI_OPEN_ADAPTER_COMPLETE_HANDLER      OpenAdapterCompleteHandler;
    NDIS_WDI_CLOSE_ADAPTER_COMPLETE_HANDLER     CloseAdapterCompleteHandler;
    NDIS_WDI_IDLE_NOTIFICATION_CONFIRM_HANDLER  UeIdleNotificationConfirm;
    NDIS_WDI_IDLE_NOTIFICATION_COMPLETE_HANDLER UeIdleNotificationComplete;
} NDIS_WDI_INIT_PARAMETERS, *PNDIS_WDI_INIT_PARAMETERS;

#define NDIS_SIZEOF_WDI_INIT_PARAMETERS_REVISION_1 \
    RTL_SIZEOF_THROUGH_FIELD(NDIS_WDI_INIT_PARAMETERS, UeIdleNotificationComplete)

typedef enum
{
    DiagnoseLevelNone = 0,
    DiagnoseLevelHardwareRegisters = 1,
    DiagnoseLevelFirmwareImageDump = 2,
    DiagnoseLevelDriverStateDump = 3
} eDiagnoseLevel;

typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_ALLOCATE_ADAPTER_HANDLER)(NDIS_HANDLE NdisMiniportHandle, NDIS_HANDLE MiniportDriverContext, PNDIS_MINIPORT_INIT_PARAMETERS MiniportInitParameters, PNDIS_WDI_INIT_PARAMETERS NdisWdiInitParameters, PNDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES RegistrationAttributes);
typedef VOID (NTAPI *MINIPORT_WDI_FREE_ADAPTER_HANDLER)(NDIS_HANDLE MiniportAdapterContext);
typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_OPEN_ADAPTER_HANDLER)(NDIS_HANDLE MiniportAdapterContext, PNDIS_MINIPORT_INIT_PARAMETERS MiniportInitParameters);
typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_CLOSE_ADAPTER_HANDLER)(NDIS_HANDLE MiniportAdapterContext);
typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_START_OPERATION_HANDLER)(NDIS_HANDLE MiniportAdapterContext);
typedef VOID (NTAPI *MINIPORT_WDI_STOP_OPERATION_HANDLER)(NDIS_HANDLE MiniportAdapterContext);
typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_POST_PAUSE_HANDLER)(NDIS_HANDLE MiniportAdapterContext, PNDIS_MINIPORT_PAUSE_PARAMETERS PauseParameters);
typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_POST_RESTART_HANDLER)(NDIS_HANDLE MiniportAdapterContext, PNDIS_MINIPORT_RESTART_PARAMETERS RestartParameters);
typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_HANG_DIAGNOSE_HANDLER)(NDIS_HANDLE MiniportAdapterContext, eDiagnoseLevel DiagnoseLevel, UINT32 BufferSize, UINT8 *FirmwareBlob, UINT32 *OutputSize);
typedef NDIS_STATUS (NTAPI *MINIPORT_WDI_IDLE_NOTIFICATION_HANDLER)(NDIS_HANDLE MiniportAdapterContext, BOOLEAN ForceIdle);
typedef VOID (NTAPI *MINIPORT_WDI_CANCEL_IDLE_NOTIFICATION_HANDLER)(NDIS_HANDLE MiniportAdapterContext);

#define NDIS_OBJECT_TYPE_MINIPORT_WDI_CHARACTERISTICS       0xC0
#define NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS_REVISION_1 1

typedef struct _NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS
{
    NDIS_OBJECT_HEADER                            Header;
    ULONG                                         WdiVersion;
    MINIPORT_WDI_ALLOCATE_ADAPTER_HANDLER         AllocateAdapterHandler;
    MINIPORT_WDI_FREE_ADAPTER_HANDLER             FreeAdapterHandler;
    MINIPORT_WDI_OPEN_ADAPTER_HANDLER             OpenAdapterHandler;
    MINIPORT_WDI_CLOSE_ADAPTER_HANDLER            CloseAdapterHandler;
    MINIPORT_WDI_START_OPERATION_HANDLER          StartOperationHandler;
    MINIPORT_WDI_STOP_OPERATION_HANDLER           StopOperationHandler;
    MINIPORT_WDI_POST_PAUSE_HANDLER               PostPauseHandler;
    MINIPORT_WDI_POST_RESTART_HANDLER             PostRestartHandler;
    MINIPORT_WDI_HANG_DIAGNOSE_HANDLER            HangDiagnoseHandler;
    MINIPORT_WDI_TAL_TXRX_INITIALIZE_HANDLER      TalTxRxInitializeHandler;
    MINIPORT_WDI_TAL_TXRX_DEINITIALIZE_HANDLER    TalTxRxDeinitializeHandler;
    MINIPORT_WDI_IDLE_NOTIFICATION_HANDLER        LeIdleNotificationHandler;
    MINIPORT_WDI_CANCEL_IDLE_NOTIFICATION_HANDLER LeCancelIdleNotificationHandler;
} NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS, *PNDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS;

#include <poppack.h>

#define NDIS_SIZEOF_MINIPORT_WDI_CHARACTERISTICS_REVISION_1 \
    RTL_SIZEOF_THROUGH_FIELD(NDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS, LeCancelIdleNotificationHandler)

#define WDI_VERSION_1_0                     0x00010000
#define WDI_VERSION_1_0_1                   0x00010001
#define WDI_VERSION_1_0_21                  0x00010015
#define WDI_VERSION_1_1_8                   0x00010108
#define WDI_VERSION_1_1_9                   0x00010109

NDIS_STATUS
NTAPI
NdisMRegisterWdiMiniportDriver(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath,
    _In_opt_ NDIS_HANDLE MiniportDriverContext,
    _In_ PNDIS_MINIPORT_DRIVER_CHARACTERISTICS MiniportDriverCharacteristics,
    _In_ PNDIS_MINIPORT_DRIVER_WDI_CHARACTERISTICS MiniportWdiCharacteristics,
    _Out_ PNDIS_HANDLE NdisMiniportDriverHandle);

VOID
NTAPI
NdisMDeregisterWdiMiniportDriver(
    _In_ NDIS_HANDLE NdisMiniportDriverHandle);

#ifdef __cplusplus
}
#endif

#endif /* _DOT11WDI_H_ */
