#include <stdbool.h>
#include <stdint.h>

#define REG32(address) (*(volatile uint32_t *)(address))
#define RCC_AHB4ENR REG32(0x5602825Cu)
#define RCC_AHB4ENSR REG32(0x56028A5Cu)
#define PWR_SVMCR3 REG32(0x5602483Cu)
#define GPIO_MODER REG32(0x56023400u)
#define GPIO_OTYPER REG32(0x56023404u)
#define GPIO_OSPEEDR REG32(0x56023408u)
#define GPIO_PUPDR REG32(0x5602340Cu)
#define GPIO_IDR REG32(0x56023410u)
#define GPIO_BSRR REG32(0x56023418u)

#define CS (1u << 1)
#define MOSI (1u << 2)
#define MISO (1u << 3)
#define WP (1u << 4)
#define HOLD (1u << 5)
#define CLK (1u << 6)

#define PROGRESS REG32(0x34183000u)
#define JEDEC_ID REG32(0x34183004u)
#define FLASH_CHECK REG32(0x34183008u)

#ifndef NOR_OFFSET
#define NOR_OFFSET 0u
#endif

extern const uint8_t image_start[];
extern const uint8_t image_end[];

static void delay_edge(void)
{
    for (unsigned i = 0; i < 40; ++i) {
        __asm volatile ("nop");
    }
}

static bool spi_init(void)
{
    RCC_AHB4ENSR = (1u << 13) | (1u << 18);
    (void)RCC_AHB4ENR;
    PWR_SVMCR3 |= 1u << 1;
    for (unsigned i = 0; !(PWR_SVMCR3 & (1u << 17)); ++i) {
        if (i == 1000000u) {
            return false;
        }
    }
    /* PN1Ã¢â‚¬â€œPN6 belong to U1600. Preload CS, WP and HOLD high. */
    const uint32_t pins = CS | MOSI | MISO | WP | HOLD | CLK;
    const uint32_t mode_mask = 0x3ffcu;
    GPIO_BSRR = CS | WP | HOLD | ((MOSI | CLK) << 16);
    GPIO_OTYPER &= ~pins;
    GPIO_OSPEEDR &= ~mode_mask;
    GPIO_PUPDR &= ~mode_mask;
    GPIO_MODER = (GPIO_MODER & ~mode_mask) |
                 ((1u << 2) | (1u << 4) | (1u << 8) | (1u << 10) | (1u << 12));
    PWR_SVMCR3 |= 1u << 9;
    delay_edge();
    return true;
}

static uint8_t transfer(uint8_t value)
{
    uint8_t received = 0;
    for (unsigned bit = 0; bit < 8; ++bit) {
        GPIO_BSRR = (value & 0x80u) ? MOSI : MOSI << 16;
        delay_edge();
        GPIO_BSRR = CLK;
        delay_edge();
        received = (uint8_t)((received << 1) | ((GPIO_IDR & MISO) != 0u));
        GPIO_BSRR = CLK << 16;
        value <<= 1;
    }
    return received;
}

static void begin(uint8_t opcode)
{
    GPIO_BSRR = CS << 16;
    delay_edge();
    transfer(opcode);
}

static void end(void)
{
    delay_edge();
    GPIO_BSRR = CS;
    delay_edge();
}

static void address(uint32_t offset)
{
    transfer((uint8_t)(offset >> 16));
    transfer((uint8_t)(offset >> 8));
    transfer((uint8_t)offset);
}

static uint32_t read_id(void)
{
    uint32_t id = 0;
    begin(0x9f);
    for (unsigned i = 0; i < 3; ++i) {
        id = (id << 8) | transfer(0);
    }
    end();
    return id;
}

static uint8_t status(void)
{
    begin(0x05);
    const uint8_t value = transfer(0);
    end();
    return value;
}

static bool wait_ready(void)
{
    for (unsigned i = 0; i < 250000; ++i) {
        if (!(status() & 1u)) {
            return true;
        }
    }
    return false;
}

#if APP_LOADER || (STAGE_BRIDGE_LOADER && PROGRAM_NOR)
static uint32_t read_word(void)
{
    uint32_t value = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
        value |= (uint32_t)transfer(0) << shift;
    }
    return value;
}

extern void jump_application(void);

#if ETHERNET_NOR_LOADER || (STAGE_BRIDGE_LOADER && PROGRAM_NOR)
#if RAVEN_STANDALONE_NOR
#define LOADED_APP_BASE 0x341a0000u
#define LOADED_APP_STACK 0x341e0000u
#define STANDALONE_NOR_OFFSET 0x90000u
#define STANDALONE_APP_LIMIT (16384u - 12u)
#define DEMO_NOR_OFFSET 0xa0000u
#define FRER_NOR_OFFSET 0x94000u
#define FRER_APP_LIMIT (24576u - 12u)
#else
#define LOADED_APP_BASE 0x34184000u
#define LOADED_APP_STACK 0x34188000u
#endif
static bool load_application(uint32_t offset, uint32_t limit)
{
    begin(0x0b);
    address(offset);
    transfer(0);

    const uint32_t magic = read_word();
    const uint32_t size = read_word();
    const uint32_t expected_crc = read_word();
    if (magic != 0x31505652u || size < 64u || size > limit) {
        end();
        return false;
    }

    uint8_t *const application = (uint8_t *)LOADED_APP_BASE;
    uint32_t crc = UINT32_MAX;
    for (uint32_t i = 0; i < size; ++i) {
        const uint8_t byte = transfer(0);
        application[i] = byte;
        crc ^= byte;
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
        }
    }
    end();

    const uint32_t *const vectors = (const uint32_t *)application;
    const uint32_t entry = vectors[1] & ~1u;
    return ~crc == expected_crc && vectors[0] == LOADED_APP_STACK && (vectors[1] & 1u) &&
           entry >= LOADED_APP_BASE + 64u && entry < LOADED_APP_BASE + size;
}
#endif
#endif
#if APP_LOADER
#if ETHERNET_NOR_LOADER

int main(void)
{
    PROGRESS = 1;
#if RAVEN_STANDALONE_NOR
    extern void raven_handoff_start(void);
    raven_handoff_start();
#endif
    if (spi_init() && read_id() == 0xef4015u && wait_ready()) {
#if RAVEN_STANDALONE_NOR
#if RAVEN_DEMO_NOR
        if (load_application(DEMO_NOR_OFFSET, FRER_APP_LIMIT)) {
            PROGRESS = 7u;
            jump_application();
        }
        if (load_application(0x9a000u, FRER_APP_LIMIT)) {
            PROGRESS = 8u;
            jump_application();
        }
#endif
#if RAVEN_FRER_NOR
        if (load_application(FRER_NOR_OFFSET, FRER_APP_LIMIT)) {
            PROGRESS = 6u;
            jump_application();
        }
#endif
        if (load_application(STANDALONE_NOR_OFFSET, STANDALONE_APP_LIMIT)) {
            PROGRESS = 5u;
            jump_application();
        }
#else
#if RAVEN_BRIDGE_NOR_LOADER
        if (load_application(0x84000u, 12288u - 12u)) {
            PROGRESS = 4;
            jump_application();
        }
#endif
        /* Two sectors for the Ethernet application, with the previous slot as fallback. */
        if (load_application(0x82000u, 8192u - 12u)) {
            PROGRESS = 3;
            jump_application();
        }
        if (load_application(0x80000u, 4096u - 12u)) {
            PROGRESS = 2;
            jump_application();
        }
#endif
    }
#if RAVEN_STANDALONE_NOR
    extern _Noreturn void raven_handoff_stalled(void);
    PROGRESS = 0xe100u;
    raven_handoff_stalled();
#else
    PROGRESS = 0xe100u;
#endif
    for (;;) {
        __asm volatile ("nop");
    }
}
#else
int main(void)
{
    PROGRESS = 1;
    if (spi_init() && read_id() == 0xef4015u && wait_ready()) {
        begin(0x0b);
        address(0x80000);
        transfer(0);
        const uint32_t magic = read_word();
        const uint32_t size = read_word();
        const uint32_t expected_crc = read_word();
        if (magic == 0x31505652u && size >= 64 && size <= 4084) {
            uint8_t *const application = (uint8_t *)0x34184000u;
            uint32_t crc = UINT32_MAX;
            for (uint32_t i = 0; i < size; ++i) {
                const uint8_t byte = transfer(0);
                application[i] = byte;
                crc ^= byte;
                for (unsigned bit = 0; bit < 8; ++bit) {
                    crc = (crc >> 1) ^ ((crc & 1u) ? 0xedb88320u : 0u);
                }
            }
            end();
            const uint32_t entry = ((const uint32_t *)application)[1] & ~1u;
            if (~crc == expected_crc && entry >= 0x34184040u && entry < 0x34184000u + size) {
                PROGRESS = 2;
                jump_application();
            }
        }
        end();
    }
#if RAVEN_STANDALONE_NOR
    extern _Noreturn void raven_handoff_stalled(void);
    PROGRESS = 0xe100u;
    raven_handoff_stalled();
#else
    PROGRESS = 0xe100u;
#endif
    for (;;) {
        __asm volatile ("nop");
    }
}
#endif
#else
static uint32_t check_image(uint32_t size)
{
    bool blank = true;
    bool matches = true;
    begin(0x0b);
    address(NOR_OFFSET);
    transfer(0); /* Eight dummy clocks, matching STM32 Boot ROM. */
    for (uint32_t i = 0; i < size; ++i) {
        const uint8_t value = transfer(0);
        blank &= value == 0xffu;
        matches &= value == image_start[i];
    }
    end();
    return matches ? 2u : (blank ? 1u : 0u);
}

#if STAGE_LOADER || STAGE_ETHERNET_LOADER || STAGE_BRIDGE_LOADER || STAGE_ADC_DIAGNOSTIC || RESTORE_APPLICATION
extern const uint8_t previous_start[];
extern const uint8_t previous_end[];
#endif

static bool program(uint32_t size)
{
    for (uint32_t offset = 0; offset < size; offset += 256u) {
        begin(0x06); /* Write enable. */
        end();
        if (!(status() & 2u)) {
            return false;
        }
        begin(0x02); /* Page program. */
        address(NOR_OFFSET + offset);
        for (uint32_t i = offset; i < size && i < offset + 256u; ++i) {
            transfer(image_start[i]);
        }
        end();
        if (!wait_ready()) {
            return false;
        }
    }
    return true;
}

#if (STAGE_ETHERNET_UPDATE || STAGE_DEMO_UPDATE) && PROGRAM_NOR
static uint32_t prepare_application_update(const volatile uint8_t *previous, unsigned sectors)
{
    unsigned erase_mask = 0;
    for (unsigned sector = 0; sector < sectors; ++sector) {
        const unsigned start = sector * 4096u;
        bool known = true;
        bool compatible = true;
        begin(0x0b);
        address(NOR_OFFSET + start);
        transfer(0);
        for (unsigned i = start; i < start + 4096u; ++i) {
            const uint8_t value = transfer(0);
            known &= value == previous[i];
            compatible &= (value & image_start[i]) == image_start[i];
        }
        end();
        if (!compatible && !known) return 0xe003u;
        if (!compatible) erase_mask |= 1u << sector;
    }

    /* Validate every sector before erasing any. Never touch the FSBL. */
    for (unsigned sector = 0; sector < sectors; ++sector) {
        if (!(erase_mask & (1u << sector))) continue;
        begin(0x06);
        end();
        if (!(status() & 2u)) return 0xe006u;
        begin(0x20);
        address(NOR_OFFSET + sector * 4096u);
        end();
        if (!wait_ready()) return 0xe006u;
    }
    return 2u;
}
#endif

static uint32_t run(void)
{
    if (!spi_init()) {
        return 0xe001u;
    }
    JEDEC_ID = read_id();
    if (JEDEC_ID != 0xef4015u || !wait_ready()) {
        return 0xe002u;
    }

    const uint32_t size = (uint32_t)((uintptr_t)image_end - (uintptr_t)image_start);
    FLASH_CHECK = check_image(size);
#if DUMP_PRIMARY && !PROGRAM_NOR
    volatile uint8_t *const snapshot = (volatile uint8_t *)0x34184000u;
    begin(0x0b);
    address(0);
    transfer(0);
    for (unsigned i = 0; i < 4096u; ++i) snapshot[i] = transfer(0);
    end();
    __asm volatile ("dmb" ::: "memory");
#endif
#if DUMP_DEMO && !PROGRAM_NOR
    volatile uint8_t *const demo_snapshot = (volatile uint8_t *)0x34190000u;
    begin(0x0b);
    address(NOR_OFFSET);
    transfer(0);
    for (uint32_t i = 0; i < size; ++i) demo_snapshot[i] = transfer(0);
    end();
    __asm volatile ("dmb" ::: "memory");
#endif
#if PROGRAM_NOR
#if STAGE_BRIDGE_LOADER
#if RAVEN_DEMO_NOR
    if (!load_application(DEMO_NOR_OFFSET, FRER_APP_LIMIT)) return 0xe007u;
#elif RAVEN_FRER_NOR
    if (!load_application(FRER_NOR_OFFSET, FRER_APP_LIMIT)) return 0xe007u;
#elif RAVEN_STANDALONE_NOR
    if (!load_application(STANDALONE_NOR_OFFSET, STANDALONE_APP_LIMIT)) return 0xe007u;
#else
    if (!load_application(0x84000u, 12288u - 12u)) return 0xe007u;
#endif
#endif
    if (FLASH_CHECK == 2u) {
        return 2u;
    }
    if (FLASH_CHECK != 1u) {
#if STAGE_DEMO_UPDATE
        const uint32_t prepared = prepare_application_update((const volatile uint8_t *)0x34190000u, size / 4096u);
        if (prepared != 2u) return prepared;
#elif STAGE_ETHERNET_UPDATE
        const uint32_t prepared = prepare_application_update((const volatile uint8_t *)0x34184000u, 2u);
        if (prepared != 2u) return prepared;
#elif STAGE_ETHERNET_APPLICATION || STAGE_BRIDGE_APPLICATION
        /* A reset during programming can leave intended bits only partly written.
           Never erase or overwrite bits that conflict with this image. */
        bool compatible = true;
        begin(0x0b);
        address(NOR_OFFSET);
        transfer(0);
        for (uint32_t i = 0; i < size; ++i) {
            if ((transfer(0) & image_start[i]) != image_start[i]) compatible = false;
        }
        end();
        if (!compatible) return 0xe003u;
#else
#if STAGE_LOADER || STAGE_ETHERNET_LOADER || STAGE_BRIDGE_LOADER || STAGE_ADC_DIAGNOSTIC || RESTORE_APPLICATION
        begin(0x0b);
        address(NOR_OFFSET);
        transfer(0);
        bool known_sector = true;
        const uint32_t previous_size = (uint32_t)((uintptr_t)previous_end - (uintptr_t)previous_start);
        for (uint32_t i = 0; i < 4096; ++i) {
            const uint8_t expected = (i < previous_size) ? previous_start[i] : 0xffu;
            known_sector &= transfer(0) == expected;
        }
        end();
        if (!known_sector) {
            return 0xe003u;
        }
        begin(0x06);
        end();
        if (!(status() & 2u)) {
            return 0xe006u;
        }
        begin(0x20); /* Erase only the verified target sector. */
        address(NOR_OFFSET);
        end();
        if (!wait_ready() || check_image(size) != 1u) {
            return 0xe006u;
        }
#else
        return 0xe003u;
#endif
#endif
    }
    if (!program(size)) {
        return 0xe004u;
    }
    if (check_image(size) != 2u) {
        return 0xe005u;
    }
#else
    (void)program;
#endif
    return 2u;
}

int main(void)
{
    PROGRESS = 1u;
    JEDEC_ID = 0u;
    FLASH_CHECK = 0u;
    PROGRESS = run();
    for (;;) {
        __asm volatile ("nop");
    }
}
#endif
