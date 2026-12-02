#include "boot.h"
#include "ir_wire.h"
#include "ota.h"
#include "stm32f0xx.h"

#define FLASH_END (OTA_STAGE_METADATA + OTA_PAGE_SIZE)
#define FLASH_ERRORS (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)

extern const uint8_t __ota_owner_key[OTA_KEY_SIZE];
__attribute__((used, section(".ota_identity")))
static const char loader_identity[] = {'P', 'E', 'E', 'P', 'O', 'T', 'A', '1'};

static void clock_init(void)
{
    FLASH->ACR = FLASH_ACR_PRFTBE | FLASH_ACR_LATENCY;
    RCC->CR2 |= RCC_CR2_HSI48ON;
    while ((RCC->CR2 & RCC_CR2_HSI48RDY) == 0U) {
    }
    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_SW | RCC_CFGR_HPRE | RCC_CFGR_PPRE)) |
                RCC_CFGR_SW_HSI48;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI48) {
    }

    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    (void)RCC->APB1ENR;
    TIM2->PSC = 47U;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->CR1 = TIM_CR1_CEN;
}

static void wait_us(uint32_t us)
{
    uint32_t start = TIM2->CNT;
    while ((uint32_t)(TIM2->CNT - start) < us) {
    }
}

static bool dedicated_charging_port(void)
{
    bool dedicated = false;

    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    RCC->APB1ENR |= RCC_APB1ENR_USBEN;
    (void)RCC->APB1ENR;
    RCC->CFGR3 &= ~RCC_CFGR3_USBSW;
    SYSCFG->CFGR1 |= SYSCFG_CFGR1_PA11_PA12_RMP;

    /* RM0091 PHY startup. D+ pull-up stays off for all detection phases. */
    USB->CNTR = USB_CNTR_FRES;
    wait_us(10U);
    USB->CNTR = 0U;
    USB->ISTR = 0U;
    /* ES0243 §2.14.5 replaces DCD with the attach delay used by STM32CubeF0. */
    USB->BCDR = USB_BCDR_BCDEN;
    wait_us(350000U);
    USB->BCDR = USB_BCDR_BCDEN | USB_BCDR_PDEN;
    wait_us(50000U);
    if ((USB->BCDR & (USB_BCDR_PDET | USB_BCDR_PS2DET)) == USB_BCDR_PDET) {
        USB->BCDR = USB_BCDR_BCDEN;
        wait_us(50000U);
        USB->BCDR = USB_BCDR_BCDEN | USB_BCDR_SDEN;
        wait_us(50000U);
        dedicated = (USB->BCDR & USB_BCDR_SDET) != 0U;
    }

    USB->BCDR = 0U;
    RCC->APB1RSTR |= RCC_APB1RSTR_USBRST;
    RCC->APB1RSTR &= ~RCC_APB1RSTR_USBRST;
    RCC->APB1ENR &= ~RCC_APB1ENR_USBEN;
    return dedicated;
}

static const uint8_t *flash_read(void *context, uint32_t address)
{
    (void)context;
    return (const uint8_t *)address;
}

static bool flash_wait(void)
{
    while ((FLASH->SR & FLASH_SR_BSY) != 0U) {
    }
    uint32_t status = FLASH->SR;
    FLASH->SR = FLASH_SR_EOP | FLASH_ERRORS;
    return (status & (FLASH_SR_EOP | FLASH_ERRORS)) == FLASH_SR_EOP;
}

static bool flash_unlock(void)
{
    (void)flash_wait();
    if ((FLASH->CR & FLASH_CR_LOCK) != 0U) {
        FLASH->KEYR = FLASH_KEY1;
        FLASH->KEYR = FLASH_KEY2;
    }
    return (FLASH->CR & FLASH_CR_LOCK) == 0U;
}

static bool flash_erase(void *context, uint32_t address)
{
    (void)context;
    if (address < OTA_APP_ADDRESS || address >= FLASH_END ||
        (address % OTA_PAGE_SIZE) != 0U || !flash_unlock()) {
        return false;
    }

    FLASH->CR = FLASH_CR_PER;
    FLASH->AR = address;
    FLASH->CR = FLASH_CR_PER | FLASH_CR_STRT;
    bool erased = flash_wait();
    FLASH->CR = FLASH_CR_LOCK;
    return erased;
}

static bool flash_program(void *context, uint32_t address, const uint8_t *bytes, size_t size)
{
    (void)context;
    if (address < OTA_APP_ADDRESS || address >= FLASH_END || size > FLASH_END - address ||
        ((address | size) & 1U) != 0U || !flash_unlock()) {
        return false;
    }

    bool programmed = true;
    FLASH->CR = FLASH_CR_PG;
    for (size_t offset = 0; offset < size; offset += 2U) {
        volatile uint16_t *target = (volatile uint16_t *)(address + offset);
        uint16_t value = (uint16_t)(bytes[offset] | ((uint16_t)bytes[offset + 1U] << 8));
        uint16_t previous = *target;

        if (previous == value) {
            continue;
        }
        if (previous != UINT16_MAX) {
            programmed = false;
            break;
        }
        *target = value;
        if (!flash_wait() || *target != value) {
            programmed = false;
            break;
        }
    }
    FLASH->CR = FLASH_CR_LOCK;
    return programmed;
}

static const ota_flash_t flash = {
    .read = flash_read,
    .erase = flash_erase,
    .program = flash_program,
};

static void receive_on_charger(void)
{
    ota_receiver_t receiver;
    ir_wire_decoder_t decoder;

    ota_receiver_init(&receiver, &flash, __ota_owner_key);
    ir_wire_reset(&decoder);

    /* PA1 AF2 is TIM2_CH2. Capture continues while flash stalls the CPU. */
    RCC->AHBENR |= RCC_AHBENR_GPIOAEN;
    (void)RCC->AHBENR;
    GPIOA->PUPDR = (GPIOA->PUPDR & ~GPIO_PUPDR_PUPDR1) | GPIO_PUPDR_PUPDR1_0;
    GPIOA->AFR[0] = (GPIOA->AFR[0] & ~GPIO_AFRL_AFSEL1) | (2U << GPIO_AFRL_AFSEL1_Pos);
    GPIOA->MODER = (GPIOA->MODER & ~GPIO_MODER_MODER1) | GPIO_MODER_MODER1_1;
    TIM2->CCMR1 = TIM_CCMR1_CC2S_0;
    TIM2->CCER = TIM_CCER_CC2E | TIM_CCER_CC2P;
    TIM2->SR = 0U;

    for (;;) {
        if ((TIM2->SR & TIM_SR_CC2IF) == 0U) {
            ir_wire_expire(&decoder, TIM2->CNT);
            continue;
        }
        uint32_t edge = TIM2->CCR2;
        if ((TIM2->SR & TIM_SR_CC2OF) != 0U) {
            TIM2->SR = (uint32_t)~TIM_SR_CC2OF;
            ir_wire_reset(&decoder);
            continue;
        }
        if (ir_wire_falling_edge(&decoder, edge) &&
            ota_receive(&receiver, decoder.record) == OTA_STAGED) {
            TIM2->CR1 = 0U;
            (void)ota_boot(&flash, __ota_owner_key);
            return;
        }
    }
}

static __attribute__((naked, noipa, noreturn)) void jump_to_vectors(
    const uint32_t *vectors __attribute__((unused)))
{
    /* No C code or stack access can follow the MSP change. */
    __asm volatile("ldr r1, [r0]\n"
                   "ldr r2, [r0, #4]\n"
                   "msr msp, r1\n"
                   "cpsie i\n"
                   "bx r2");
}

static __attribute__((noreturn)) void start_application(uint32_t release)
{
    const uint32_t *vectors = (const uint32_t *)OTA_APP_ADDRESS;

    RCC->APB1RSTR |= RCC_APB1RSTR_TIM2RST;
    RCC->APB1RSTR &= ~RCC_APB1RSTR_TIM2RST;
    RCC->APB1ENR &= ~RCC_APB1ENR_TIM2EN;
    for (unsigned index = 0; index < PEEP_VECTOR_WORDS; ++index) {
        __ram_vectors[index] = vectors[index];
    }
    __boot_release = release;
    SYSCFG->CFGR1 = (SYSCFG->CFGR1 & ~SYSCFG_CFGR1_MEM_MODE) | SYSCFG_CFGR1_MEM_MODE;
    __DSB();
    __ISB();
    jump_to_vectors(vectors);
}

int main(void)
{
    __disable_irq();
    clock_init();

    bool charger = dedicated_charging_port();
    uint32_t release = ota_boot(&flash, __ota_owner_key);
    if (charger) {
        receive_on_charger();
    } else if (release != 0U) {
        start_application(release);
    }

    /* VBUS powers this board. Stay disconnected until power is removed. */
    for (;;) {
        __WFI();
    }
}
