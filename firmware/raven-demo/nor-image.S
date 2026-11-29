.section .rodata.nor_image, "a", %progbits
.global image_start
.global image_end
#if STAGE_BRIDGE_APPLICATION
.equ image_start, 0x34184000
#if RAVEN_FRER_NOR
.equ image_end, 0x3418a000
#elif RAVEN_STANDALONE_NOR
.equ image_end, 0x34188000
#else
.equ image_end, 0x34187000
#endif
#else
image_start:
#if STAGE_BRIDGE_LOADER && RAVEN_DEMO_NOR
#define NOR_IMAGE "build/raven-demo-primary-sector.bin"
#elif STAGE_BRIDGE_LOADER && RAVEN_FRER_NOR
#define NOR_IMAGE "build/raven-frer-primary-sector.bin"
#elif STAGE_BRIDGE_LOADER && RAVEN_STANDALONE_NOR
#define NOR_IMAGE "build/raven-standalone-primary-sector.bin"
#elif STAGE_BRIDGE_LOADER
#define NOR_IMAGE "build/raven-bridge-primary-sector.bin"
#elif STAGE_ETHERNET_LOADER
#define NOR_IMAGE "build/ethernet-fsbl.bin"
#elif STAGE_ETHERNET_APPLICATION
#define NOR_IMAGE "build/ethernet-application-nor.bin"
#elif STAGE_LOADER
#define NOR_IMAGE "build/handoff-fsbl.bin"
#elif STAGE_ADC_DIAGNOSTIC
#define NOR_IMAGE "build/adc-application-1v8-nor.bin"
#elif STAGE_APPLICATION
#define NOR_IMAGE "build/application-nor.bin"
#else
#define NOR_IMAGE "build/blink-fsbl.bin"
#endif
.incbin NOR_IMAGE
image_end:
#endif

#if STAGE_ETHERNET_LOADER || STAGE_BRIDGE_LOADER || STAGE_LOADER || STAGE_ADC_DIAGNOSTIC || RESTORE_APPLICATION
.global previous_start
.global previous_end
#if STAGE_BRIDGE_LOADER && CHECK_PRIMARY_SNAPSHOT
.equ previous_start, 0x34187000
.equ previous_end, 0x34188000
#else
previous_start:
#if STAGE_BRIDGE_LOADER
.incbin "build/ethernet-fsbl.bin"
#elif STAGE_ETHERNET_LOADER
.incbin "build/handoff-fsbl.bin"
#elif STAGE_ADC_DIAGNOSTIC
.incbin "build/application-nor.bin"
#elif RESTORE_APPLICATION
.incbin "build/adc-application-1v8-nor.bin"
#else
.incbin "build/blink-fsbl.bin"
#endif
previous_end:
#endif
#endif