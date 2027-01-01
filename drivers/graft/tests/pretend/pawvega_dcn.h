/* Register numbers of Raven's screen part (DCN 1.0), four of each, taken by a script from the names in Linux's amdgpu headers (MIT). */
static const uint32_t HUBP_CNTL[4] = { 0x3a26, 0x3aea, 0x3bae, 0x3c72 }; /* HUBPn_DCHUBP_CNTL */
static const uint32_t HUBP_CONFIG[4] = { 0x3a19, 0x3add, 0x3ba1, 0x3c65 }; /* HUBPn_DCSURF_SURFACE_CONFIG */
static const uint32_t HUBP_TILING[4] = { 0x3a1b, 0x3adf, 0x3ba3, 0x3c67 }; /* HUBPn_DCSURF_TILING_CONFIG */
static const uint32_t HUBP_VIEW_START[4] = { 0x3a1c, 0x3ae0, 0x3ba4, 0x3c68 }; /* HUBPn_DCSURF_PRI_VIEWPORT_START */
static const uint32_t HUBP_VIEW_SIZE[4] = { 0x3a1d, 0x3ae1, 0x3ba5, 0x3c69 }; /* HUBPn_DCSURF_PRI_VIEWPORT_DIMENSION */
static const uint32_t HUBP_PITCH[4] = { 0x3a3b, 0x3aff, 0x3bc3, 0x3c87 }; /* HUBPREQn_DCSURF_SURFACE_PITCH */
static const uint32_t HUBP_ADDR[4] = { 0x3a3d, 0x3b01, 0x3bc5, 0x3c89 }; /* HUBPREQn_DCSURF_PRIMARY_SURFACE_ADDRESS */
static const uint32_t HUBP_ADDR_HI[4] = { 0x3a3e, 0x3b02, 0x3bc6, 0x3c8a }; /* HUBPREQn_DCSURF_PRIMARY_SURFACE_ADDRESS_HIGH */
static const uint32_t HUBP_FLIP[4] = { 0x3a4e, 0x3b12, 0x3bd6, 0x3c9a }; /* HUBPREQn_DCSURF_FLIP_CONTROL */
static const uint32_t HUBP_FLIP_INT[4] = { 0x3a52, 0x3b16, 0x3bda, 0x3c9e }; /* HUBPREQn_DCSURF_SURFACE_FLIP_INTERRUPT */
static const uint32_t HUBP_INUSE[4] = { 0x3a57, 0x3b1b, 0x3bdf, 0x3ca3 }; /* HUBPREQn_DCSURF_SURFACE_EARLIEST_INUSE */
static const uint32_t HUBP_INUSE_HI[4] = { 0x3a58, 0x3b1c, 0x3be0, 0x3ca4 }; /* HUBPREQn_DCSURF_SURFACE_EARLIEST_INUSE_HIGH */
static const uint32_t RECOUT_START[4] = { 0x413a, 0x4255, 0x4370, 0x448b }; /* DSCLn_RECOUT_START */
static const uint32_t RECOUT_SIZE[4] = { 0x413b, 0x4256, 0x4371, 0x448c }; /* DSCLn_RECOUT_SIZE */
static const uint32_t MPCC_TOP[4] = { 0x4af0, 0x4b0b, 0x4b26, 0x4b41 }; /* MPCCn_MPCC_TOP_SEL */
static const uint32_t MPCC_BOT[4] = { 0x4af1, 0x4b0c, 0x4b27, 0x4b42 }; /* MPCCn_MPCC_BOT_SEL */
static const uint32_t MPCC_STATUS[4] = { 0x4afd, 0x4b18, 0x4b33, 0x4b4e }; /* MPCCn_MPCC_STATUS */
static const uint32_t MPC_OUT[4] = { 0x4bef, 0x4bf0, 0x4bf1, 0x4bf2 }; /* MPC_OUTn_MUX */
static const uint32_t OTG_CONTROL[4] = { 0x5001, 0x5081, 0x5101, 0x5181 }; /* OTGn_OTG_CONTROL */
static const uint32_t OTG_BLANK[4] = { 0x5002, 0x5082, 0x5102, 0x5182 }; /* OTGn_OTG_BLANK_CONTROL */
static const uint32_t OTG_H_BLANK[4] = { 0x4feb, 0x506b, 0x50eb, 0x516b }; /* OTGn_OTG_H_BLANK_START_END */
static const uint32_t OTG_V_BLANK[4] = { 0x4ff6, 0x5076, 0x50f6, 0x5176 }; /* OTGn_OTG_V_BLANK_START_END */
static const uint32_t OTG_H_TOTAL[4] = { 0x4fea, 0x506a, 0x50ea, 0x516a }; /* OTGn_OTG_H_TOTAL */
static const uint32_t OTG_TOGETHER[4] = { 0x4ffd, 0x507d, 0x50fd, 0x517d }; /* OTGn_OTG_FORCE_COUNT_NOW_CNTL */
static const uint32_t OTG_V_TOTAL[4] = { 0x4fef, 0x506f, 0x50ef, 0x516f }; /* OTGn_OTG_V_TOTAL */
static const uint32_t OTG_STATUS[4] = { 0x5009, 0x5089, 0x5109, 0x5189 }; /* OTGn_OTG_STATUS */
static const uint32_t OTG_POSITION[4] = { 0x500a, 0x508a, 0x510a, 0x518a }; /* OTGn_OTG_STATUS_POSITION */
static const uint32_t OTG_FRAMES[4] = { 0x500c, 0x508c, 0x510c, 0x518c }; /* OTGn_OTG_STATUS_FRAME_COUNT */
static const uint32_t OTG_CLOCK[4] = { 0x5048, 0x50c8, 0x5148, 0x51c8 }; /* OTGn_OTG_CLOCK_CONTROL */
static const uint32_t OTG_LOCK[4] = { 0x504d, 0x50cd, 0x514d, 0x51cd }; /* OTGn_OTG_MASTER_UPDATE_LOCK */
static const uint32_t OTG_SYNC[4] = { 0x504c, 0x50cc, 0x514c, 0x51cc }; /* OTGn_OTG_GLOBAL_SYNC_STATUS */
static const uint32_t OTG_LINE_INT[4] = { 0x5026, 0x50a6, 0x5126, 0x51a6 }; /* OTGn_OTG_VERTICAL_INTERRUPT0_CONTROL */
static const uint32_t OPTC_CLOCK[4] = { 0x4f8d, 0x4f9d, 0x4fad, 0x4fbd }; /* ODMn_OPTC_INPUT_CLOCK_CONTROL */
static const uint32_t AUX_CONTROL[4] = { 0x5410, 0x542c, 0x5448, 0x5464 }; /* DP_AUXn_AUX_CONTROL */
static const uint32_t AUX_GO[4] = { 0x5411, 0x542d, 0x5449, 0x5465 }; /* DP_AUXn_AUX_SW_CONTROL */
static const uint32_t AUX_ARB[4] = { 0x5412, 0x542e, 0x544a, 0x5466 }; /* DP_AUXn_AUX_ARB_CONTROL */
static const uint32_t AUX_ACK[4] = { 0x5413, 0x542f, 0x544b, 0x5467 }; /* DP_AUXn_AUX_INTERRUPT_CONTROL */
static const uint32_t AUX_STATUS[4] = { 0x5414, 0x5430, 0x544c, 0x5468 }; /* DP_AUXn_AUX_SW_STATUS */
static const uint32_t AUX_DATA[4] = { 0x5416, 0x5432, 0x544e, 0x546a }; /* DP_AUXn_AUX_SW_DATA */
static const uint32_t HPD_STATUS[4] = { 0x53d4, 0x53dc, 0x53e4, 0x53ec }; /* HPDn_DC_HPD_INT_STATUS */
static const uint32_t HPD_INT[4] = { 0x53d5, 0x53dd, 0x53e5, 0x53ed }; /* HPDn_DC_HPD_INT_CONTROL */
static const uint32_t DP_STREAM[4] = { 0x55cc, 0x56cc, 0x57cc, 0x58cc }; /* DPn_DP_VID_STREAM_CNTL */
static const uint32_t DP_TRAINING[4] = { 0x55d8, 0x56d8, 0x57d8, 0x58d8 }; /* DPn_DP_DPHY_TRAINING_PATTERN_SEL */
#define R_DOMAIN0_PG_CONFIG 0x354a /* then its status, then the next one: 16 of them */
#define R_MASTER_COMM_CNTL_REG 0x35bd
#define R_LVTMA_PWRSEQ_CNTL 0x5d43
#define R_LVTMA_PWRSEQ_STATE 0x5d44
#define R_DC_GPIO_HPD_A 0x5db5
#define R_DC_GPIO_HPD_Y 0x5db7
#define R_DCHUBBUB_TEST_DEBUG_DATA 0x39fb
