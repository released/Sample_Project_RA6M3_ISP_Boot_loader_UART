/*_____ I N C L U D E S ____________________________________________________*/
#include "hal_data.h"
#include "isp_project_config.h"
#include "ra6m3_isp.h"
#include "ra6m3_page_writer.h"
#include "ra6m3_board.h"

/*_____ D E C L A R A T I O N S ____________________________________________*/
static Ra6m3PageWriter g_writer;
static unsigned char g_flash_ready;
static unsigned char g_flash_fault;
static unsigned char g_session;
static unsigned long g_next_erase;
static uint32_t g_ram_vectors[128] __attribute__((aligned(512)));

/*_____ D E F I N I T I O N S ______________________________________________*/

/*_____ M A C R O S ________________________________________________________*/

/*_____ F U N C T I O N S __________________________________________________*/
static void __attribute__((section(".ram_from_flash"), noinline)) RamFault(void)
{
    __disable_irq();
    for (;;)
    {
        __NOP();
    }
}

static unsigned char ProgramPage(void *context, unsigned long address, const unsigned char *bytes)
{
    fsp_err_t result;

    (void)context;
    if (!g_flash_ready || g_flash_fault || !g_session ||
        address < RA6M3_IMAGE_APP_START || address >= RA6M3_IMAGE_RESERVED_START ||
        (address & 127UL) || ((uintptr_t)bytes & 3U) ||
        (uintptr_t)bytes < RA6M3_IMAGE_RAM_START ||
        (uintptr_t)bytes > RA6M3_IMAGE_STACK_END - RA6M3_IMAGE_WRITE_SIZE)
    {
        return 0U;
    }
    /* Active IRQ vectors, their complete code/constant closure and the FSP PE
     * chain live in RAM. Keep IIC/SCI/tick service running during Code Flash PE.
     */
    result = R_FLASH_HP_Write(&g_flash_ctrl, (uint32_t)(uintptr_t)bytes,
                              (uint32_t)address, RA6M3_IMAGE_WRITE_SIZE);
    if (result != FSP_SUCCESS)
    {
        g_flash_fault = 1U;
        return 0U;
    }
    return 1U;
}

unsigned char Ra6m3FlashInit(void)
{
    const uint32_t *vectors;
    uint32_t used;
    uint32_t at;
    unsigned long irq;

    if (g_flash_ready || R_FSP_SystemClockHzGet(FSP_PRIV_CLOCK_FCLK) < 20000000UL ||
        R_FSP_SystemClockHzGet(FSP_PRIV_CLOCK_FCLK) > 60000000UL ||
        g_flash_cfg.data_flash_bgo || R_FLASH_HP_Open(&g_flash_ctrl, &g_flash_cfg) != FSP_SUCCESS)
    {
        return 0U;
    }
    vectors = (const uint32_t *)(uintptr_t)SCB->VTOR;
    used = 16U + VECTOR_DATA_IRQ_COUNT;
    if (used > RA6M3_IMAGE_VECTOR_COUNT)
    {
        return 0U;
    }
    irq = Ra6m3BoardIrqSave();
    for (at = 0U; at < 128U; ++at)
    {
        g_ram_vectors[at] = (at < used) ? vectors[at] : 0U;
        if (at >= 2U && at < 16U && g_ram_vectors[at])
        {
            g_ram_vectors[at] = (uint32_t)(uintptr_t)RamFault;
        }
        if (at >= 16U && g_ram_vectors[at] &&
            (g_ram_vectors[at] < RA6M3_IMAGE_RAM_START ||
             g_ram_vectors[at] >= RA6M3_IMAGE_STACK_END || !(g_ram_vectors[at] & 1U)))
        {
            Ra6m3BoardIrqRestore(irq);
            return 0U;
        }
    }
    SCB->VTOR = (uint32_t)(uintptr_t)g_ram_vectors;
    __DSB();
    __ISB();
    Ra6m3BoardIrqRestore(irq);
    g_flash_ready = 1U;
    g_next_erase = RA6M3_IMAGE_APP_START;
    return 1U;
}

unsigned char Ra6m3FlashErase(unsigned long address)
{
    if (!g_flash_ready || g_flash_fault || address < RA6M3_IMAGE_APP_START ||
        address >= RA6M3_IMAGE_RESERVED_START || (address & (RA6M3_IMAGE_ERASE_SIZE - 1UL)))
    {
        return 0U;
    }
    if (address == RA6M3_IMAGE_APP_START)
    {
        /* A new validated START reaches this callback at its first WRITE. */
        Ra6m3PageWriterBegin(&g_writer, ProgramPage, 0);
        g_session = 1U;
        g_next_erase = address;
    }
    if (!g_session || address != g_next_erase ||
        R_FLASH_HP_Erase(&g_flash_ctrl, (uint32_t)address, 1U) != FSP_SUCCESS)
    {
        g_flash_fault = 1U;
        Ra6m3PageWriterCancel(&g_writer);
        return 0U;
    }
    g_next_erase += RA6M3_IMAGE_ERASE_SIZE;
    return 1U;
}

unsigned char Ra6m3FlashWrite(unsigned long address, const unsigned char *bytes)
{
    return (unsigned char)(g_flash_ready && !g_flash_fault && g_session &&
                            Ra6m3PageWriterPut(&g_writer, address, bytes));
}

unsigned char Ra6m3FlashFlush(void)
{
    if (g_flash_fault)
    {
        return 0U;
    }
    return (unsigned char)(!g_session || Ra6m3PageWriterFlush(&g_writer));
}

void Ra6m3FlashCancel(void)
{
    Ra6m3PageWriterCancel(&g_writer);
    g_session = 0U;
}
