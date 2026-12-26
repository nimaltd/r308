/**
 * @file        test_r308.c
 * @brief       Host unit tests for r308, over a UART, a module and a person the tests make up.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 *
 * @copyright   (c) 2026 Nima Askari (NimaLTD)
 *              SPDX-License-Identifier: Apache-2.0
 *              See LICENSE.md in the project root for the full license text.
 */

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <setjmp.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "r308.h"
#include "unity.h"

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

#define IDS                 1000U
#define MS                  1000ULL     /* The clock counts microseconds. */
#define NOBODY              0U          /* No finger on the glass.        */
#define FOREVER             UINT64_MAX
#define NONE                0xFFFFU     /* No id.                         */

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/* What may go wrong with answer number `fault_at`, counted from the last clear. */
typedef enum
{
    FINE,
    BAD_BIT,        /* A bit of byte `where` is wrong.                              */
    LOST_BYTE,      /* Byte `where` never comes.                                    */
    LOST_ANSWER,    /* None of it comes.                                            */
    OVERRUN,        /* An interrupt kept the UART's from byte `where`.              */
    STRAY,          /* `where` bytes come right before it that are not part of it. */

} fault_t;

/*
 * ****************************************************************************************************
 * Global variables
 * ****************************************************************************************************
*/

static r308_t             fp;
static UART_HandleTypeDef uart;

/* The clock, in microseconds, and the tick it began with. */
static uint64_t now;
static uint32_t tick_base;
static uint32_t primask;
static void     (*at_tick)(void);   /* What happens at the next look at the tick. */

/* The UART. */
static bool              irq_off;   /* CubeMX has its interrupt off. */
static const uint8_t     *tx_data;
static uint16_t          tx_size;
static uint16_t          tx_done;
static uint64_t          tx_start;
static HAL_StatusTypeDef tx_answer;
static HAL_StatusTypeDef rx_answer;
static uint8_t           dr;
static bool              dr_full;
static bool              overrun;
static bool              fifo;

/* The module. */
static bool     on;
static uint64_t wakes;              /* When it is there after its power came.              */
static uint16_t size;               /* How many fingers it holds.                          */
static bool     tells;              /* It knows the command that says so.                  */
static uint8_t  password_code;      /* What it says to the password 0.                     */
static bool     locked;             /* And it does nothing without the right one.          */
static uint8_t  templates[IDS];     /* Which finger is under an id, NOBODY for none.       */
static uint8_t  image;              /* The finger it has a picture of.                     */
static bool     image_bad;
static uint8_t  bad_code;           /* What it says of a bad one.                          */
static uint8_t  rooms[3];           /* Rooms 1 and 2, for a touch each.                    */
static bool     merged;
static uint32_t half_images;        /* So many of the next pictures do not come out.       */
static uint32_t think;              /* How long a command takes it, in microseconds.       */
static uint8_t  refuse;             /* It answers this command...                          */
static uint8_t  refusal;            /* ...with this code.                                  */
static uint8_t  heard[32];
static uint8_t  heard_size;
static uint8_t  asked;              /* The picture it takes ends with its answer.          */

/* Its answers on their way. */
static uint8_t  queue[4][28];
static uint8_t  queue_size[4];
static uint64_t due[4];
static uint32_t queued;
static uint32_t stale;              /* So many of them are from another time. */
static uint32_t sent_out;           /* Answers begun since the last clear.    */
static uint8_t  out_at;             /* The next byte of the first of them.    */
static uint64_t out_next;           /* When it is over.                       */
static uint32_t strays;
static fault_t  fault;
static uint32_t fault_at;
static uint32_t where;

/* What it heard. */
static uint8_t  commands[4096];
static uint32_t command_count;
static uint8_t  last_packet[32];
static uint32_t bad_packets;
static uint32_t too_early;          /* Commands while it was still at the last one. */

/* The person. */
static uint8_t       glass;         /* The finger on it, or NOBODY.            */
static bool          dirty;         /* It gives a bad image.                   */
static uint32_t      dirty_touches; /* So many of the next touches are dirty.  */
static uint8_t       hand[8];       /* The finger of each touch to come.       */
static uint32_t      touch;
static uint32_t      reaction;      /* Microseconds from a prompt to the hand. */
static uint64_t      put_at;        /* When the finger goes on or off.         */
static uint64_t      lift_at;
static bool          obeys;
static r308_prompt_t prompts[32];
static uint32_t      prompt_count;
static uint32_t      cancel_at_prompt; /* Cancel from inside this one, from 1 up. */

/* The RTOS. */
static bool       has_rtos;
static uint32_t   mutexes;
static bool       mutex_held;
static osal_err_t create_answer;
static osal_err_t lock_answer;
static uint32_t   pauses;
static void       (*other_thread)(void);

static jmp_buf  assert_jump;
static bool     assert_expected;
static uint32_t seed;

/*
 * ****************************************************************************************************
 * Private function prototypes
 * ****************************************************************************************************
*/

static void turn(void);

/*
 * ****************************************************************************************************
 * The CPU and the RTOS
 * ****************************************************************************************************
*/

void assert_failed(uint8_t *file, uint32_t line)
{
    (void)file;
    (void)line;

    if (!assert_expected)
    {
        TEST_FAIL_MESSAGE("assert_param failed");
    }

    longjmp(assert_jump, 1);
}

static void spend(uint64_t us)
{
    uint64_t until = now + us;

    while (now < until)
    {
        /* With nothing on the line, larger steps do. */
        now += ((queued == 0U) && (tx_data == NULL) && ((until - now) > 20U)) ? 20U : 1U;
        turn();
    }
}

uint32_t HAL_GetTick(void)
{
    void (*meanwhile)(void) = at_tick;

    if (meanwhile != NULL)
    {
        at_tick = NULL;
        meanwhile();
    }

    spend(1U);

    return tick_base + (uint32_t)(now / MS);
}

uint32_t __get_PRIMASK(void)
{
    return primask;
}

void __set_PRIMASK(uint32_t priMask)
{
    TEST_ASSERT_EQUAL_UINT32(1U, primask);
    primask = priMask;
    spend(1U);
}

void __disable_irq(void)
{
    primask = 1U;
    spend(3U);
}

void osal_pause(void)
{
    TEST_ASSERT_EQUAL_UINT32(0U, primask);
    pauses++;

    /* To the next tick, or one turn of a loop. */
    spend(has_rtos ? (MS - (now % MS)) : 20U);

    if (other_thread != NULL)
    {
        other_thread();
    }
}

osal_err_t osal_mutex_create(osal_mutex_t *mutex)
{
    TEST_ASSERT_EQUAL_PTR(&fp.priv.mutex, mutex);
    mutexes += (create_answer == OSAL_ERR_NONE) ? 1U : 0U;

    return create_answer;
}

osal_err_t osal_mutex_lock(osal_mutex_t *mutex, uint32_t timeout_ms)
{
    TEST_ASSERT_EQUAL_PTR(&fp.priv.mutex, mutex);
    TEST_ASSERT_EQUAL_HEX32(HAL_MAX_DELAY, timeout_ms);
    TEST_ASSERT_EQUAL_UINT32(1U, mutexes);
    TEST_ASSERT_FALSE(mutex_held);
    mutex_held = (lock_answer == OSAL_ERR_NONE);

    return lock_answer;
}

void osal_mutex_unlock(osal_mutex_t *mutex)
{
    TEST_ASSERT_EQUAL_PTR(&fp.priv.mutex, mutex);
    TEST_ASSERT_TRUE(mutex_held);
    mutex_held = false;
}

/*
 * ****************************************************************************************************
 * The module
 * ****************************************************************************************************
*/

static uint32_t char_us(void)
{
    return ((10U * 1000000U) + uart.Init.BaudRate - 1U) / uart.Init.BaudRate;
}

static uint16_t word_at(const uint8_t *data)
{
    return (uint16_t)((data[0] << 8U) | data[1]);
}

static uint16_t sum_of(const uint8_t *packet)
{
    uint32_t sum = 0U;

    for (uint32_t i = 6U; i < (7U + (uint32_t)word_at(&packet[7])); i++)
    {
        sum += packet[i];
    }

    return (uint16_t)sum;
}

/* An answer: its code, and `more` bytes that start with these two words. */
static void say(uint8_t code, uint8_t more, uint16_t first, uint16_t second)
{
    static const uint8_t head[] = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x07U };
    uint8_t              *packet = queue[queued];

    TEST_ASSERT_TRUE(queued < 4U);
    memset(packet, 0, sizeof(queue[0]));
    memcpy(packet, head, sizeof(head));
    packet[8]          = (uint8_t)(3U + more);
    packet[9]          = code;
    packet[10]         = (uint8_t)(first >> 8U);
    packet[11]         = (uint8_t)first;
    packet[12]         = (more > 2U) ? (uint8_t)(second >> 8U) : 0U;
    packet[13]         = (more > 2U) ? (uint8_t)second : 0U;
    packet[14]         = (more > 4U) ? (uint8_t)(size >> 8U) : 0U;
    packet[15]         = (more > 4U) ? (uint8_t)size : 0U;
    packet[10U + more] = 0U;
    packet[11U + more] = 0U;

    /* The words above may have gone over the end of a short one. */
    if (more == 0U)
    {
        packet[10] = 0U;
        packet[11] = 0U;
    }

    {
        uint16_t sum = sum_of(packet);

        packet[10U + more] = (uint8_t)(sum >> 8U);
        packet[11U + more] = (uint8_t)sum;
    }

    queue_size[queued] = (uint8_t)(12U + more);
    due[queued]        = now + think;
    queued++;
}

static uint16_t find(uint8_t finger, uint16_t from, uint16_t many)
{
    uint16_t id = NONE;

    for (uint32_t i = from; (i < ((uint32_t)from + many)) && (i < size); i++)
    {
        id = ((id == NONE) && (templates[i] == finger)) ? (uint16_t)i : id;
    }

    return id;
}

static uint16_t count(void)
{
    uint16_t total = 0U;

    for (uint16_t i = 0U; i < IDS; i++)
    {
        total += (templates[i] != NOBODY) ? 1U : 0U;
    }

    return total;
}

/* The module has a whole packet. */
static void module_hears(void)
{
    static const uint8_t head[]    = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x01U };
    static const uint8_t lengths[] = { 0U, 3U, 4U, 0U, 8U, 3U, 6U, 0U, 0U, 0U, 0U, 0U, 7U, 3U, 0U, 3U,
                                       0U, 0U, 0U, 7U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 0U, 3U };
    uint8_t              command   = heard[9];
    uint16_t             length    = word_at(&heard[7]);
    uint16_t             id;

    memcpy(last_packet, heard, sizeof(heard));
    commands[command_count % sizeof(commands)] = command;
    command_count++;

    if ((memcmp(heard, head, sizeof(head)) != 0) || (command >= sizeof(lengths)) ||
        (length != lengths[command]) || (sum_of(heard) != word_at(&heard[7U + length])))
    {
        bad_packets++;
        say(0x01U, 0U, 0U, 0U);
    }
    else if (queued > stale)
    {
        too_early++;
    }
    else if ((command == 0x0FU) && !tells)
    {
        /* Never heard of it. */
    }
    else if (command == 0x13U)
    {
        TEST_ASSERT_EQUAL_HEX16(0U, word_at(&heard[10]) | word_at(&heard[12]));
        say(password_code, 0U, 0U, 0U);
    }
    else if (locked)
    {
        say(0x21U, 0U, 0U, 0U);
    }
    else if (command == refuse)
    {
        say(refusal, 0U, 0U, 0U);
    }
    else
    {
        switch (command)
        {
            case 0x01U:
                /* What is on the glass at the end of it. */
                asked = 1U;
                say(0x02U, 0U, 0U, 0U);
                break;

            case 0x02U:
                TEST_ASSERT_TRUE((heard[10] == 1U) || (heard[10] == 2U));
                TEST_ASSERT_TRUE(image != NOBODY);
                if (image_bad)
                {
                    say(bad_code, 0U, 0U, 0U);
                }
                else
                {
                    rooms[heard[10]] = image;
                    merged           = false;
                    say(0x00U, 0U, 0U, 0U);
                }
                break;

            case 0x04U:
                TEST_ASSERT_TRUE((heard[10] == 1U) || (heard[10] == 2U));
                id = find(rooms[heard[10]], word_at(&heard[11]), word_at(&heard[13]));
                say((id == NONE) ? 0x09U : 0x00U, 4U, (id == NONE) ? 0U : id, (id == NONE) ? 0U : 77U);
                break;

            case 0x05U:
                merged = (rooms[1] == rooms[2]);
                say(merged ? 0x00U : 0x0AU, 0U, 0U, 0U);
                break;

            case 0x06U:
                TEST_ASSERT_TRUE(merged);
                id = word_at(&heard[11]);
                TEST_ASSERT_TRUE(id < size);
                templates[id] = rooms[heard[10]];
                say(0x00U, 0U, 0U, 0U);
                break;

            case 0x0CU:
                TEST_ASSERT_EQUAL_UINT16(1U, word_at(&heard[12]));
                templates[word_at(&heard[10])] = NOBODY;
                say(0x00U, 0U, 0U, 0U);
                break;

            case 0x0DU:
                memset(templates, NOBODY, sizeof(templates));
                say(0x00U, 0U, 0U, 0U);
                break;

            case 0x0FU:
                say(0x00U, 16U, 0U, 9U);
                break;

            default:
                TEST_ASSERT_EQUAL_HEX8(0x1DU, command);
                say(0x00U, 2U, count(), 0U);
                break;
        }
    }
}

/* The picture is taken when its answer goes out. */
static void module_sees(void)
{
    uint8_t  code = 0x02U;
    uint8_t  *packet = queue[queued - 1U];
    uint16_t sum;

    asked = 0U;

    if (glass != NOBODY)
    {
        code         = (half_images > 0U) ? 0x03U : 0x00U;
        half_images -= (half_images > 0U) ? 1U : 0U;
        image        = glass;
        image_bad    = dirty;
    }

    packet[9]  = code;
    sum        = sum_of(packet);
    packet[10] = (uint8_t)(sum >> 8U);
    packet[11] = (uint8_t)sum;
}

/* A byte is in, from the module. */
static void arrive(uint8_t byte)
{
    overrun = overrun || dr_full;
    dr      = dr_full ? dr : byte;
    dr_full = true;
}

/* The UART's interrupt. */
static void isr(void)
{
    if (dr_full && (uart.RxState == HAL_UART_STATE_BUSY_RX))
    {
        *uart.pRxBuffPtr = dr;
        uart.pRxBuffPtr++;
        uart.RxXferCount--;
        dr_full = false;

        /* The HAL's own way with these two: the reception is over. */
        if ((uart.RxXferCount == 0U) || overrun)
        {
            uart.RxState = HAL_UART_STATE_READY;
        }

        overrun = false;
    }

    if ((tx_data != NULL) && (tx_done == tx_size))
    {
        tx_data     = NULL;
        uart.gState = HAL_UART_STATE_READY;
    }
}

/* The module's answers, byte by byte. */
static void module_speaks(void)
{
    if ((queued > 0U) && (now >= due[0]) && (now >= out_next))
    {
        bool    here = (fault != FINE) && (sent_out == fault_at);
        uint8_t byte;

        if ((asked != 0U) && (queued == 1U) && (out_at == 0U))
        {
            module_sees();
        }

        byte = queue[0][out_at];

        if (here && (fault == STRAY) && (strays < where))
        {
            /* What looks like a header is among them. */
            static const uint8_t junk[] = { 0xEFU, 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0x07U, 0x00U };

            arrive(junk[strays % sizeof(junk)]);
            strays++;
            out_next = now + char_us();
        }
        else
        {
            if (here && (fault == BAD_BIT) && (out_at == where))
            {
                byte ^= 0x10U;
            }

            if (!(here && ((fault == LOST_ANSWER) || ((fault == LOST_BYTE) && (out_at == where)))))
            {
                arrive(byte);
            }

            if (here && (fault == OVERRUN) && (out_at == where))
            {
                overrun = true;
            }

            out_next = now + char_us();
            out_at++;

            if (out_at == queue_size[0])
            {
                out_at = 0U;
                strays = 0U;
                sent_out++;
                queued--;
                stale -= (stale > 0U) ? 1U : 0U;
                memmove(queue[0], queue[1], queued * sizeof(queue[0]));
                memmove(&queue_size[0], &queue_size[1], queued * sizeof(queue_size[0]));
                memmove(&due[0], &due[1], queued * sizeof(due[0]));
            }
        }
    }
}

/* One microsecond of everything. */
static void turn(void)
{
    if (now >= put_at)
    {
        glass          = hand[(touch < 7U) ? touch : 7U];
        dirty          = (dirty_touches > 0U);
        dirty_touches -= dirty ? 1U : 0U;
        touch++;
        put_at = FOREVER;
    }

    if (now >= lift_at)
    {
        glass   = NOBODY;
        lift_at = FOREVER;
    }

    if (!on && (now >= wakes))
    {
        on         = true;
        heard_size = 0U;
    }

    if (on)
    {
        module_speaks();
    }

    /* Without its interrupt the UART gets no second byte. */
    if ((tx_data != NULL) && (tx_done < (irq_off ? 1U : tx_size)) &&
        (now >= (tx_start + ((tx_done + 1ULL) * char_us()))))
    {
        if (on)
        {
            heard[heard_size] = tx_data[tx_done];
            heard_size++;
        }

        tx_done++;

        if ((heard_size >= 9U) && (heard_size == (9U + word_at(&heard[7]))))
        {
            heard_size = 0U;
            module_hears();
        }
    }

    if ((primask == 0U) && !irq_off)
    {
        isr();
    }
}

static void power_off(void)
{
    on     = false;
    wakes  = FOREVER;
    queued = 0U;
    out_at = 0U;
}

/*
 * ****************************************************************************************************
 * The HAL
 * ****************************************************************************************************
*/

HAL_StatusTypeDef HAL_UART_Transmit_IT(UART_HandleTypeDef *huart, const uint8_t *pData, uint16_t Size)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    TEST_ASSERT_TRUE(Size <= sizeof(fp.priv.tx));
    TEST_ASSERT_NULL(tx_data);

    /* The answer may come at once. */
    TEST_ASSERT_EQUAL_HEX32(HAL_UART_STATE_BUSY_RX, uart.RxState);

    if (tx_answer == HAL_OK)
    {
        tx_data     = pData;
        tx_size     = Size;
        tx_done     = 0U;
        tx_start    = now;
        uart.gState = HAL_UART_STATE_BUSY_TX;
    }

    return tx_answer;
}

HAL_StatusTypeDef HAL_UART_Receive_IT(UART_HandleTypeDef *huart, uint8_t *pData, uint16_t Size)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    TEST_ASSERT_EQUAL_PTR(fp.priv.rx, pData);
    TEST_ASSERT_EQUAL_UINT16(sizeof(fp.priv.rx), Size);
    TEST_ASSERT_EQUAL_HEX32(HAL_UART_STATE_READY, uart.RxState);
    TEST_ASSERT_FALSE(fifo);

    if (rx_answer == HAL_OK)
    {
        uart.pRxBuffPtr  = pData;
        uart.RxXferCount = Size;
        uart.RxState     = HAL_UART_STATE_BUSY_RX;
    }

    return rx_answer;
}

HAL_StatusTypeDef HAL_UART_AbortReceive(UART_HandleTypeDef *huart)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    uart.RxState     = HAL_UART_STATE_READY;
    uart.RxXferCount = 0U;

    return HAL_OK;
}

HAL_StatusTypeDef HAL_UART_Abort(UART_HandleTypeDef *huart)
{
    tx_data     = NULL;
    uart.gState = HAL_UART_STATE_READY;

    return HAL_UART_AbortReceive(huart);
}

HAL_StatusTypeDef HAL_UARTEx_DisableFifoMode(UART_HandleTypeDef *huart)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    fifo = false;

    return HAL_OK;
}

void uart_clear_overrun(UART_HandleTypeDef *huart)
{
    TEST_ASSERT_EQUAL_PTR(&uart, huart);
    overrun = false;
}

/*
 * ****************************************************************************************************
 * Helpers
 * ****************************************************************************************************
*/

void r308_prompt_cb(r308_t *handle, r308_prompt_t prompt)
{
    TEST_ASSERT_EQUAL_PTR(&fp, handle);
    TEST_ASSERT_EQUAL_UINT32(0U, primask);
    TEST_ASSERT_TRUE(prompt_count < 32U);
    prompts[prompt_count] = prompt;
    prompt_count++;

    if (prompt_count == cancel_at_prompt)
    {
        r308_cancel(handle);
    }

    if (obeys)
    {
        lift_at = (prompt != R308_PROMPT_PUT) ? (now + reaction) : lift_at;
        put_at  = (prompt == R308_PROMPT_PUT) ? (now + reaction) : put_at;
    }
}

static uint32_t any(uint32_t below)
{
    seed = (seed * 1103515245U) + 12345U;

    return (seed >> 8U) % below;
}

static void is(r308_err_t expected, r308_err_t err)
{
    TEST_ASSERT_EQUAL_UINT32(expected, err);
}

static void good(r308_err_t err)
{
    is(R308_ERR_NONE, err);
}

static void clear(void)
{
    command_count    = 0U;
    prompt_count     = 0U;
    cancel_at_prompt = 0U;
    sent_out         = 0U;
    fault            = FINE;
    touch            = 0U;
    pauses           = 0U;
}

static void begin(void)
{
    good(r308_init(&fp, &uart));
    clear();
}

/* A finger that comes after a while, and stays for as long. */
static void comes(uint8_t finger, uint32_t after_ms, uint32_t stay_ms)
{
    memset(hand, finger, sizeof(hand));
    touch   = 0U;
    put_at  = now + (after_ms * MS);
    lift_at = put_at + (stay_ms * MS);
}

static void leaves(void)
{
    glass   = NOBODY;
    put_at  = FOREVER;
    lift_at = FOREVER;
}

/* The loop of a program with a job, that comes by every so many microseconds. */
static r308_err_t follow(uint32_t every)
{
    r308_err_t err;

    do
    {
        spend(every);
        err = r308_process(&fp);
        TEST_ASSERT_TRUE(now < (4000ULL * 1000U * MS));
    }
    while (err == R308_ERR_BUSY);

    is(err, r308_process(&fp));

    return err;
}

static uint32_t ms_since(uint64_t start)
{
    return (uint32_t)((now - start) / MS);
}

static void expect_prompts(const char *letters)
{
    char got[33] = { 0 };

    for (uint32_t i = 0U; i < prompt_count; i++)
    {
        got[i] = "PLA"[prompts[i]];
    }

    TEST_ASSERT_EQUAL_STRING(letters, got);
}

/* Whatever happened, the next ones work, and the module had no reason to complain. */
static void works(void)
{
    uint16_t id    = 1000U;
    uint16_t total = 1000U;

    clear();
    leaves();
    refuse = 0U;
    good(r308_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT16(count(), total);

    memset(templates, NOBODY, sizeof(templates));
    templates[77] = 9U;
    comes(9U, 30U, 500U);
    good(r308_identify(&fp, &id, 2000U));
    TEST_ASSERT_EQUAL_UINT16(77U, id);
    TEST_ASSERT_EQUAL_UINT32(0U, bad_packets);
    TEST_ASSERT_EQUAL_UINT32(0U, too_early);
    TEST_ASSERT_FALSE(mutex_held);
    leaves();
}

void setUp(void)
{
    memset(&fp, 0xA5, sizeof(fp));
    memset(&uart, 0, sizeof(uart));
    uart.Init.BaudRate   = 57600U;
    uart.Init.WordLength = UART_WORDLENGTH_8B;
    uart.Init.Parity     = UART_PARITY_NONE;
    uart.gState          = HAL_UART_STATE_READY;
    uart.RxState         = HAL_UART_STATE_READY;
#ifdef STUB_NO_FIFO
    fifo                 = false;
#else
    fifo                 = true;
#endif

    now       = 0U;
    tick_base = 0xFFFFFE00U;        /* It turns over in the middle of most tests. */
    primask   = 0U;
    irq_off   = false;
    tx_data   = NULL;
    tx_answer = HAL_OK;
    rx_answer = HAL_OK;
    at_tick   = NULL;
    dr_full   = false;
    overrun   = false;

    on            = true;
    wakes         = 0U;
    size          = 500U;
    tells         = true;
    password_code = 0U;
    locked        = false;
    memset(templates, NOBODY, sizeof(templates));
    memset(rooms, NOBODY, sizeof(rooms));
    image         = NOBODY;
    image_bad     = false;
    bad_code      = 0x07U;
    merged        = false;
    half_images   = 0U;
    think         = 3000U;
    refuse        = 0U;
    heard_size    = 0U;
    asked         = 0U;
    queued        = 0U;
    stale         = 0U;
    out_at        = 0U;
    out_next      = 0U;
    strays        = 0U;
    bad_packets   = 0U;
    too_early     = 0U;

    glass         = NOBODY;
    dirty         = false;
    dirty_touches = 0U;
    memset(hand, 5, sizeof(hand));
    reaction      = 400U * MS;
    put_at        = FOREVER;
    lift_at       = FOREVER;
    obeys         = true;

    has_rtos        = true;
    mutexes         = 0U;
    mutex_held      = false;
    create_answer   = OSAL_ERR_NONE;
    lock_answer     = OSAL_ERR_NONE;
    other_thread    = NULL;
    assert_expected = false;
    seed            = 1U;
    clear();
}

void tearDown(void)
{
    TEST_ASSERT_FALSE(mutex_held);
    TEST_ASSERT_EQUAL_UINT32(0U, primask);
}

/*
 * ****************************************************************************************************
 * The start
 * ****************************************************************************************************
*/

static void test_init_finds_the_module_and_asks_what_it_holds(void)
{
    static const uint8_t expected[] = { 0x13U, 0x0FU };

    size = 120U;
    good(r308_init(&fp, &uart));
    TEST_ASSERT_EQUAL_UINT32(2U, command_count);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, commands, 2U);
    TEST_ASSERT_EQUAL_UINT32(1U, mutexes);
    TEST_ASSERT_TRUE(ms_since(0U) < 50U);
    is(R308_ERR_INVALID, r308_delete(&fp, 120U));
    good(r308_delete(&fp, 119U));
    works();

    /* One that holds more than any R308. */
    {
        uint16_t id = 0U;

        setUp();
        size = 1000U;
        begin();
        templates[999] = 4U;
        glass          = 4U;
        good(r308_identify(&fp, &id, 100U));
        TEST_ASSERT_EQUAL_UINT16(999U, id);
        works();
    }
}

static void test_packets_are_as_the_manual_has_them(void)
{
    static const uint8_t password[] = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x01U, 0x00U,
                                        0x07U, 0x13U, 0U, 0U, 0U, 0U, 0x00U, 0x1BU };
    static const uint8_t picture[]  = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x01U, 0x00U,
                                        0x03U, 0x01U, 0x00U, 0x05U };
    static const uint8_t empty[]    = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x01U, 0x00U,
                                        0x03U, 0x0DU, 0x00U, 0x11U };
    static const uint8_t erase[]    = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x01U, 0x00U,
                                        0x07U, 0x0CU, 0x01U, 0x2CU, 0x00U, 0x01U, 0x00U, 0x42U };
    static const uint8_t search[]   = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x01U, 0x00U, 0x08U,
                                        0x04U, 0x01U, 0x00U, 0x00U, 0x01U, 0xF4U, 0x01U, 0x03U };
    static const uint8_t one[]      = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x01U, 0x00U, 0x08U,
                                        0x04U, 0x01U, 0x01U, 0x2CU, 0x00U, 0x01U, 0x00U, 0x3CU };
    uint16_t             id         = 0U;

    tells = false;
    good(r308_init(&fp, &uart));
    clear();
    good(r308_wake(&fp));
    TEST_ASSERT_EQUAL_HEX8(0x13U, commands[0]);
    TEST_ASSERT_EQUAL_UINT8(16U, sizeof(password));
    refuse  = 0x13U;
    tells   = true;
    good(r308_delete_all(&fp));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(empty, last_packet, sizeof(empty));
    good(r308_delete(&fp, 300U));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(erase, last_packet, sizeof(erase));
    is(R308_ERR_NO_FINGER, r308_identify(&fp, &id, 20U));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(picture, last_packet, sizeof(picture));
    glass = 4U;
    is(R308_ERR_NO_MATCH, r308_identify(&fp, &id, 20U));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(search, last_packet, sizeof(search));
    is(R308_ERR_NO_MATCH, r308_verify(&fp, 300U, 20U));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(one, last_packet, sizeof(one));

    power_off();
    TEST_ASSERT_EQUAL_UINT32(0U, bad_packets);
    is(R308_ERR_TIMEOUT, r308_wake(&fp));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(password, fp.priv.tx, sizeof(password));
}

static void test_init_waits_for_a_module_that_starts(void)
{
    for (uint32_t after = 0U; after <= 700U; after += 20U)
    {
        setUp();
        on    = false;
        wakes = after * MS;
        good(r308_init(&fp, &uart));
        TEST_ASSERT_TRUE(ms_since(0U) <= (after + 250U));
        works();
    }
}

static void test_init_gives_up_and_can_be_called_again(void)
{
    power_off();
    is(R308_ERR_TIMEOUT, r308_init(&fp, &uart));
    TEST_ASSERT_TRUE((ms_since(0U) >= 1000U) && (ms_since(0U) < 1250U));
    TEST_ASSERT_EQUAL_UINT32(0U, mutexes);
    is(R308_ERR_INVALID, r308_delete(&fp, 1U));
    is(R308_ERR_INVALID, r308_wake(&fp));
    is(R308_ERR_INVALID, r308_enroll_nb(&fp, 1U, 100U));

    wakes = 0U;
    good(r308_init(&fp, &uart));
    TEST_ASSERT_EQUAL_UINT32(1U, mutexes);
    works();
}

/* A module that does not know how to say what it holds. */
static void test_init_takes_500_when_nothing_else_is_said(void)
{
    tells = false;
    good(r308_init(&fp, &uart));
    is(R308_ERR_INVALID, r308_delete(&fp, 500U));
    good(r308_delete(&fp, 499U));
    works();

    setUp();
    size = 0U;
    good(r308_init(&fp, &uart));
    size = 500U;
    is(R308_ERR_INVALID, r308_delete(&fp, 500U));
    good(r308_delete(&fp, 499U));
    works();

    /* One that answers, but with an error. */
    setUp();
    refuse  = 0x0FU;
    refusal = 0x01U;
    good(r308_init(&fp, &uart));
    works();
}

/* The other password of the two that the manuals name, and one of its own. */
static void test_init_with_a_password(void)
{
    uint16_t total = 0U;

    password_code = 0x13U;
    begin();
    TEST_ASSERT_TRUE(ms_since(0U) < 50U);
    is(R308_ERR_INVALID, r308_delete(&fp, 500U));
    works();

    setUp();
    password_code = 0x13U;
    locked        = true;
    is(R308_ERR_MODULE, r308_init(&fp, &uart));
    is(R308_ERR_INVALID, r308_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT32(0U, mutexes);
}

/* The STM32 had a reset, and the answer to what it asked before is still to come. */
static void test_init_does_not_take_an_old_answer_for_its_own(void)
{
    static const uint8_t codes[] = { 0x00U, 0x02U, 0x07U, 0x09U };

    for (uint32_t i = 0U; i < 4U; i++)
    {
        for (uint32_t more = 0U; more <= 4U; more += 2U)
        {
            for (uint32_t after = 0U; after < 25000U; after += 500U)
            {
                setUp();
                size   = 200U;
                think  = after;
                say(codes[i], (uint8_t)more, 0x1234U, 0x5678U);
                think  = 3000U;
                stale  = 1U;
                good(r308_init(&fp, &uart));
                TEST_ASSERT_EQUAL_UINT16(200U, fp.priv.capacity);
                spend(30U * MS);
                too_early = 0U;
                works();
            }
        }
    }
}

static void test_init_refuses_a_uart_that_does_not_fit(void)
{
    uart.Init.WordLength = UART_WORDLENGTH_9B;
    is(R308_ERR_INVALID, r308_init(&fp, &uart));
    uart.Init.Parity = UART_PARITY_EVEN;
    is(R308_ERR_INVALID, r308_init(&fp, &uart));
    uart.Init.WordLength = UART_WORDLENGTH_8B;
    is(R308_ERR_INVALID, r308_init(&fp, &uart));
    uart.Init.Parity   = UART_PARITY_NONE;
    uart.Init.BaudRate = 0U;
    is(R308_ERR_INVALID, r308_init(&fp, &uart));
    TEST_ASSERT_EQUAL_UINT32(0U, command_count);
    is(R308_ERR_INVALID, r308_process(&fp));
    is(R308_ERR_INVALID, r308_delete(&fp, 1U));
}

static void test_init_says_that_there_is_no_mutex(void)
{
    uint16_t total = 0U;

    create_answer = OSAL_ERR_MUTEX;
    is(R308_ERR_MUTEX, r308_init(&fp, &uart));
    is(R308_ERR_INVALID, r308_get_count(&fp, &total));

    create_answer = OSAL_ERR_NONE;
    begin();
    lock_answer = OSAL_ERR_MUTEX;
    is(R308_ERR_MUTEX, r308_get_count(&fp, &total));
    is(R308_ERR_MUTEX, r308_wake(&fp));
    TEST_ASSERT_EQUAL_UINT32(0U, command_count);
    lock_answer = OSAL_ERR_NONE;
    works();
}

/* What the module says on its own at its start is in the UART before the first command. */
static void test_bytes_from_before_the_first_command_do_no_harm(void)
{
    dr_full = true;
    overrun = true;
    begin();
    dr_full = true;
    overrun = true;
    works();
}

static void test_other_baud_rates(void)
{
    static const uint32_t rates[] = { 9600U, 19200U, 38400U, 115200U };

    for (uint32_t i = 0U; i < 4U; i++)
    {
        setUp();
        uart.Init.BaudRate = rates[i];
        begin();
        works();
    }
}

static void test_the_uart_interrupt_is_off(void)
{
    uint16_t total = 0U;

    irq_off = true;
    is(R308_ERR_UART, r308_init(&fp, &uart));

    irq_off    = false;
    heard_size = 0U;
    begin();
    irq_off = true;
    is(R308_ERR_UART, r308_get_count(&fp, &total));
    irq_off    = false;
    heard_size = 0U;
    works();
}

static void test_the_uart_refuses(void)
{
    uint16_t id = 0U;

    begin();
    tx_answer = HAL_BUSY;
    is(R308_ERR_UART, r308_identify(&fp, &id, 100U));
    is(R308_ERR_UART, r308_identify_nb(&fp, &id, 100U));
    is(R308_ERR_UART, r308_process(&fp));
    tx_answer = HAL_OK;
    rx_answer = HAL_ERROR;
    is(R308_ERR_UART, r308_identify(&fp, &id, 100U));
    rx_answer = HAL_OK;
    works();

    /* In the middle of a job. */
    good(r308_identify_nb(&fp, &id, 1000U));
    tx_answer = HAL_BUSY;
    is(R308_ERR_UART, follow(100U));
    tx_answer = HAL_OK;
    works();
}

/*
 * ****************************************************************************************************
 * Whose finger
 * ****************************************************************************************************
*/

static void test_identify(void)
{
    static const uint8_t end[] = { 0x01U, 0x02U, 0x04U };
    uint16_t             id    = 1000U;

    begin();
    templates[0]   = 4U;
    templates[499] = 5U;
    comes(5U, 1500U, 800U);
    good(r308_identify(&fp, &id, 3000U));
    TEST_ASSERT_EQUAL_UINT16(499U, id);
    TEST_ASSERT_TRUE((ms_since(0U) >= 1500U) && (ms_since(0U) < 1650U));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(end, &commands[command_count - 3U], 3U);
    TEST_ASSERT_EQUAL_UINT32(0U, prompt_count);

    /* Still there, it is read again. */
    good(r308_identify(&fp, &id, 3000U));
    TEST_ASSERT_EQUAL_UINT16(499U, id);
    spend(1000U * MS);

    comes(4U, 10U, 800U);
    good(r308_identify(&fp, &id, 3000U));
    TEST_ASSERT_EQUAL_UINT16(0U, id);
    works();
}

static void test_identify_a_stranger(void)
{
    uint16_t id = 1000U;

    begin();
    comes(6U, 50U, 500U);
    is(R308_ERR_NO_MATCH, r308_identify(&fp, &id, 1000U));
    TEST_ASSERT_EQUAL_UINT16(1000U, id);
    works();
}

static void test_a_bad_touch(void)
{
    static const uint8_t codes[] = { 0x06U, 0x07U, 0x15U };

    for (uint32_t i = 0U; i < 3U; i++)
    {
        uint16_t id = 1000U;

        setUp();
        begin();
        templates[3]  = 6U;
        bad_code      = codes[i];
        dirty_touches = 2U;
        comes(6U, 50U, 500U);
        is(R308_ERR_IMAGE, r308_identify(&fp, &id, 1000U));
        TEST_ASSERT_EQUAL_UINT16(1000U, id);
        spend(1000U * MS);
        comes(6U, 50U, 500U);
        is(R308_ERR_IMAGE, r308_verify(&fp, 3U, 1000U));
        TEST_ASSERT_EQUAL_UINT32(0U, prompt_count);
        works();
    }
}

/* A picture that does not come out is taken again. */
static void test_a_picture_that_fails(void)
{
    uint16_t id = 1000U;

    begin();
    templates[3] = 6U;
    half_images  = 4U;
    comes(6U, 50U, 500U);
    good(r308_identify(&fp, &id, 1000U));
    TEST_ASSERT_EQUAL_UINT16(3U, id);
    TEST_ASSERT_EQUAL_UINT32(0U, half_images);
    works();
}

static void test_nobody_comes(void)
{
    static const uint32_t times[] = { 0U, 1U, 50U, 1000U, 20000U };

    for (uint32_t i = 0U; i < 5U; i++)
    {
        uint16_t id    = 1000U;
        uint64_t start;

        setUp();
        begin();
        start = now;
        is(R308_ERR_NO_FINGER, r308_identify(&fp, &id, times[i]));
        TEST_ASSERT_TRUE((ms_since(start) >= times[i]) && (ms_since(start) <= (times[i] + 12U)));
        TEST_ASSERT_TRUE(command_count >= 1U);
        is(R308_ERR_NO_FINGER, r308_verify(&fp, 7U, times[i]));
        TEST_ASSERT_EQUAL_UINT16(1000U, id);
        works();
    }
}

static void test_for_ever(void)
{
    uint16_t id = 1000U;

    begin();
    templates[2] = 4U;
    comes(4U, 100000U, 500U);
    good(r308_identify(&fp, &id, HAL_MAX_DELAY));
    TEST_ASSERT_EQUAL_UINT16(2U, id);
    works();
}

static void test_verify(void)
{
    begin();
    templates[300] = 4U;
    templates[301] = 5U;
    comes(4U, 50U, 500U);
    good(r308_verify(&fp, 300U, 1000U));
    is(R308_ERR_NO_MATCH, r308_verify(&fp, 301U, 1000U));
    is(R308_ERR_NO_MATCH, r308_verify(&fp, 299U, 1000U));
    clear();
    is(R308_ERR_INVALID, r308_verify(&fp, 500U, 1000U));
    TEST_ASSERT_EQUAL_UINT32(0U, command_count);
    works();
}

/* The time for a touch is not the time for the module. */
static void test_a_slow_module(void)
{
    uint16_t id = 1000U;

    begin();
    templates[1] = 4U;
    think        = 900U * 1000U;
    glass        = 4U;
    good(r308_identify(&fp, &id, 100U));
    TEST_ASSERT_EQUAL_UINT16(1U, id);

    think = 4990U * 1000U;
    good(r308_delete(&fp, 1U));
    think = 5100U * 1000U;
    is(R308_ERR_TIMEOUT, r308_delete(&fp, 1U));
    think = 3000U;
    spend(200U * MS);
    works();
}

/*
 * ****************************************************************************************************
 * A new finger
 * ****************************************************************************************************
*/

static void test_enroll(void)
{
    /* At 255 and 256 the two bytes of an id change places, and the sum goes over one byte. */
    static const uint16_t ids[] = { 0U, 1U, 241U, 242U, 255U, 256U, 499U };

    for (uint32_t i = 0U; i < 7U; i++)
    {
        setUp();
        begin();
        good(r308_enroll(&fp, ids[i], 5000U));
        expect_prompts("PLP");
        TEST_ASSERT_EQUAL_UINT8(5U, templates[ids[i]]);
        TEST_ASSERT_EQUAL_UINT16(1U, count());
        works();
    }

    clear();
    is(R308_ERR_INVALID, r308_enroll(&fp, 500U, 5000U));
    TEST_ASSERT_EQUAL_UINT32(0U, command_count + prompt_count);
}

static void test_enroll_an_id_again(void)
{
    /* The same finger. */
    begin();
    templates[7] = 5U;
    good(r308_enroll(&fp, 7U, 5000U));
    expect_prompts("PLP");
    TEST_ASSERT_EQUAL_UINT8(5U, templates[7]);
    spend(1000U * MS);

    /* Another one in its place. */
    clear();
    leaves();
    memset(hand, 6, sizeof(hand));
    good(r308_enroll(&fp, 7U, 5000U));
    TEST_ASSERT_EQUAL_UINT8(6U, templates[7]);

    /* One that is there under another id. */
    clear();
    leaves();
    is(R308_ERR_DUPLICATE, r308_enroll(&fp, 8U, 5000U));
    expect_prompts("P");
    TEST_ASSERT_EQUAL_UINT16(1U, count());
    works();
}

static void test_the_time_is_for_each_touch(void)
{
    begin();
    reaction = 900U * MS;
    good(r308_enroll(&fp, 12U, 1000U));
    TEST_ASSERT_TRUE(ms_since(0U) > 2700U);
    works();
}

static void test_enroll_with_bad_touches(void)
{
    begin();
    dirty_touches = 2U;
    good(r308_enroll(&fp, 12U, 5000U));
    expect_prompts("PAPAPLP");
    TEST_ASSERT_EQUAL_UINT8(5U, templates[12]);
    works();

    /* The second touch, which stays the second. */
    setUp();
    begin();
    good(r308_enroll_nb(&fp, 12U, 5000U));
    while (prompt_count < 2U)
    {
        spend(100U);
        is(R308_ERR_BUSY, r308_process(&fp));
    }
    dirty_touches = 1U;
    good(follow(100U));
    expect_prompts("PLPAP");
    TEST_ASSERT_EQUAL_UINT8(5U, templates[12]);
    works();
}

static void test_enroll_with_two_fingers(void)
{
    begin();
    hand[1] = 6U;
    is(R308_ERR_MISMATCH, r308_enroll(&fp, 12U, 5000U));
    expect_prompts("PLP");
    TEST_ASSERT_EQUAL_UINT16(0U, count());
    works();
}

static void test_enroll_with_nobody(void)
{
    uint64_t start;

    begin();
    obeys = false;
    start = now;
    is(R308_ERR_NO_FINGER, r308_enroll(&fp, 12U, 300U));
    TEST_ASSERT_TRUE((ms_since(start) >= 300U) && (ms_since(start) < 312U));
    expect_prompts("P");

    /* And with somebody who does not let go, whether a picture comes out or not. */
    for (uint32_t i = 0U; i < 2U; i++)
    {
        clear();
        glass = 5U;
        is(R308_ERR_BUSY, (good(r308_enroll_nb(&fp, 12U, 300U)), r308_process(&fp)));
        while (prompt_count < 2U)
        {
            spend(100U);
            is(R308_ERR_BUSY, r308_process(&fp));
        }
        half_images = i * 1000U;
        start       = now;
        is(R308_ERR_NO_FINGER, follow(100U));
        TEST_ASSERT_TRUE((ms_since(start) >= 299U) && (ms_since(start) < 312U));
        expect_prompts("PL");
        half_images = 0U;
    }

    TEST_ASSERT_EQUAL_UINT16(0U, count());
    works();
}

static void test_enroll_says_what_the_module_says(void)
{
    static const uint8_t    commands_[] = { 0x01U, 0x02U, 0x04U, 0x05U, 0x06U, 0x06U, 0x06U };
    static const uint8_t    codes[]     = { 0x01U, 0x13U, 0x01U, 0x01U, 0x18U, 0x0BU, 0x55U };
    static const r308_err_t names[]     = { R308_ERR_ANSWER, R308_ERR_MODULE, R308_ERR_ANSWER,
                                            R308_ERR_ANSWER, R308_ERR_MODULE, R308_ERR_INVALID,
                                            R308_ERR_MODULE };

    for (uint32_t i = 0U; i < 7U; i++)
    {
        setUp();
        begin();
        refuse  = commands_[i];
        refusal = codes[i];
        is(names[i], r308_enroll(&fp, 12U, 1000U));
        TEST_ASSERT_EQUAL_UINT16(0U, count());
        works();
    }

    /* While it waits for the finger to go. */
    setUp();
    begin();
    good(r308_enroll_nb(&fp, 12U, 5000U));
    while (prompt_count < 2U)
    {
        spend(100U);
        is(R308_ERR_BUSY, r308_process(&fp));
    }
    refuse  = 0x01U;
    refusal = 0x55U;
    is(R308_ERR_MODULE, follow(100U));
    works();

    /* At the second touch. */
    setUp();
    begin();
    good(r308_enroll_nb(&fp, 12U, 5000U));
    while (prompt_count < 3U)
    {
        spend(100U);
        is(R308_ERR_BUSY, r308_process(&fp));
    }
    refuse  = 0x02U;
    refusal = 0x01U;
    is(R308_ERR_ANSWER, follow(100U));
    works();
}

/*
 * ****************************************************************************************************
 * A cancel
 * ****************************************************************************************************
*/

static uint64_t cancel_time;

static void cancels(void)
{
    if (now >= cancel_time)
    {
        r308_cancel(&fp);
        cancel_time = FOREVER;
    }
}

static void test_cancel_from_another_thread(void)
{
    uint16_t id = 1000U;

    for (uint32_t i = 0U; i < 120U; i++)
    {
        setUp();
        begin();
        cancel_time  = now + (20U * MS) + (i * 100U);
        other_thread = cancels;
        is(R308_ERR_CANCELLED, r308_identify(&fp, &id, HAL_MAX_DELAY));
        TEST_ASSERT_TRUE(ms_since(0U) < 80U);
        other_thread = NULL;
        works();
    }
}

static void test_cancel_at_every_prompt(void)
{
    for (uint32_t i = 1U; i <= 4U; i++)
    {
        setUp();
        begin();
        cancel_at_prompt = i;

        if (i < 4U)
        {
            uint32_t before;

            is(R308_ERR_CANCELLED, r308_enroll(&fp, 12U, HAL_MAX_DELAY));
            TEST_ASSERT_EQUAL_UINT16(0U, count());
            TEST_ASSERT_EQUAL_UINT32(i, prompt_count);

            /* Nothing more is asked of the module after it. */
            before = command_count;
            spend(100U * MS);
            TEST_ASSERT_EQUAL_UINT32(before, command_count);
        }
        else
        {
            good(r308_enroll(&fp, 12U, HAL_MAX_DELAY));
        }

        works();
    }
}

/* Too late, the finger counts. Before it, the finger does not. */
static void test_a_cancel_around_the_finger(void)
{
    uint32_t found = 0U;
    uint32_t ended = 0U;

    for (uint32_t i = 0U; i < 300U; i++)
    {
        uint16_t   id = 1000U;
        r308_err_t err;

        setUp();
        begin();
        templates[1] = 4U;
        comes(4U, 50U, 400U);
        cancel_time  = now + (30U * MS) + (i * 200U);
        other_thread = cancels;
        err          = r308_identify(&fp, &id, HAL_MAX_DELAY);
        other_thread = NULL;
        found       += (err == R308_ERR_NONE) ? 1U : 0U;
        ended       += (err == R308_ERR_CANCELLED) ? 1U : 0U;
        TEST_ASSERT_EQUAL_UINT16((err == R308_ERR_NONE) ? 1U : 1000U, id);
        works();
    }

    TEST_ASSERT_EQUAL_UINT32(300U, found + ended);
    TEST_ASSERT_TRUE((found > 50U) && (ended > 50U));
}

static void test_a_cancel_with_nothing_to_end(void)
{
    begin();
    r308_cancel(&fp);
    works();

    /* A single command comes to its own end. */
    think        = 50000U;
    cancel_time  = now + (10U * MS);
    other_thread = cancels;
    good(r308_delete(&fp, 1U));
    TEST_ASSERT_TRUE(cancel_time == FOREVER);
    other_thread = NULL;
    think        = 3000U;
    works();
}

static void test_the_module_goes_away(void)
{
    uint16_t id = 1000U;
    uint64_t start;

    begin();
    good(r308_identify_nb(&fp, &id, 100U));
    spend(5U * MS);
    power_off();
    start = now;
    is(R308_ERR_TIMEOUT, follow(1000U));
    TEST_ASSERT_TRUE((ms_since(start) >= 4990U) && (ms_since(start) < 5010U));

    start = now;
    is(R308_ERR_TIMEOUT, r308_delete(&fp, 1U));
    TEST_ASSERT_TRUE((ms_since(start) >= 5000U) && (ms_since(start) < 5010U));
    is(R308_ERR_TIMEOUT, r308_wake(&fp));

    /* Back, and it needs its time. */
    wakes = now + (300U * MS);
    size  = 240U;
    good(r308_wake(&fp));
    TEST_ASSERT_EQUAL_UINT32(1U, mutexes);
    is(R308_ERR_INVALID, r308_delete(&fp, 240U));
    works();
}

/*
 * ****************************************************************************************************
 * Without waiting
 * ****************************************************************************************************
*/

static void test_jobs(void)
{
    static const uint32_t every[] = { 1U, 100U, 1000U, 20000U, 100000U };

    for (uint32_t i = 0U; i < 5U; i++)
    {
        uint16_t id = 1000U;

        setUp();
        begin();
        lock_answer = OSAL_ERR_MUTEX;
        good(r308_enroll_nb(&fp, 12U, 5000U));
        is(R308_ERR_BUSY, r308_process(&fp));
        good(follow(every[i]));
        expect_prompts("PLP");
        TEST_ASSERT_EQUAL_UINT8(5U, templates[12]);
        spend(1000U * MS);

        leaves();
        comes(5U, 100U, 400U);
        good(r308_identify_nb(&fp, &id, 5000U));
        good(follow(every[i]));
        TEST_ASSERT_EQUAL_UINT16(12U, id);
        spend(1000U * MS);

        templates[13] = 6U;
        comes(6U, 100U, 400U);
        good(r308_verify_nb(&fp, 12U, 5000U));
        is(R308_ERR_NO_MATCH, follow(every[i]));
        spend(1000U * MS);

        good(r308_identify_nb(&fp, &id, HAL_MAX_DELAY));
        spend(50U * MS);
        is(R308_ERR_BUSY, r308_process(&fp));
        r308_cancel(&fp);
        is(R308_ERR_CANCELLED, follow(every[i]));
        TEST_ASSERT_EQUAL_UINT32(0U, pauses);
        lock_answer = OSAL_ERR_NONE;
        works();
    }
}

static void test_one_job_at_a_time(void)
{
    uint16_t id    = 1000U;
    uint16_t other = 1000U;
    uint32_t before;

    begin();
    templates[1] = 4U;
    comes(4U, 300U, 400U);
    good(r308_identify_nb(&fp, &id, 5000U));
    before = command_count;
    is(R308_ERR_BUSY, r308_identify_nb(&fp, &other, 5000U));
    is(R308_ERR_BUSY, r308_verify_nb(&fp, 1U, 5000U));
    is(R308_ERR_BUSY, r308_enroll_nb(&fp, 2U, 5000U));
    is(R308_ERR_BUSY, r308_identify(&fp, &other, 5000U));
    is(R308_ERR_BUSY, r308_delete(&fp, 1U));
    is(R308_ERR_BUSY, r308_wake(&fp));
    TEST_ASSERT_EQUAL_UINT32(before, command_count);
    TEST_ASSERT_EQUAL_UINT32(0U, prompt_count);
    TEST_ASSERT_TRUE(now < (200U * MS));
    good(follow(100U));
    TEST_ASSERT_EQUAL_UINT16(1U, id);
    TEST_ASSERT_EQUAL_UINT16(1000U, other);
    works();
}

static void barges_in(void)
{
    uint16_t id = 1000U;

    is(R308_ERR_BUSY, r308_identify_nb(&fp, &id, 100U));
    is(R308_ERR_BUSY, r308_process(&fp));
}

/* Another thread comes while the first has the module and has not sent its command yet. */
static void test_two_threads_begin_at_once(void)
{
    uint16_t id = 1000U;

    begin();
    templates[1] = 4U;
    glass        = 4U;
    good(r308_identify(&fp, &id, 1000U));
    clear();
    id      = 1000U;
    at_tick = barges_in;
    good(r308_identify_nb(&fp, &id, 1000U));
    good(follow(100U));
    TEST_ASSERT_EQUAL_UINT16(1U, id);
    TEST_ASSERT_EQUAL_UINT32(3U, command_count);
    works();
}

/* A time is never shorter than it says, wherever in a tick it begins. */
static void test_the_time_in_full(void)
{
    uint16_t id = 1000U;

    begin();
    for (uint32_t i = 0U; i < 100U; i++)
    {
        uint64_t start;

        spend((MS - (now % MS)) + (i * 10U));
        start = now;
        good(r308_identify_nb(&fp, &id, 15U));
        is(R308_ERR_NO_FINGER, follow(5U));
        TEST_ASSERT_TRUE((now - start) >= (15U * MS));
        TEST_ASSERT_TRUE((now - start) <= (25U * MS));
    }
}

static uint32_t looks;

static void looks_in(void)
{
    /* It started nothing, so it only sees that something runs. */
    is(R308_ERR_BUSY, r308_process(&fp));
    looks++;
}

static void test_process_from_another_thread_leaves_a_waiting_call_alone(void)
{
    uint16_t id = 1000U;

    begin();
    looks        = 0U;
    templates[1] = 4U;
    comes(4U, 100U, 400U);
    other_thread = looks_in;
    good(r308_identify(&fp, &id, 1000U));
    other_thread = NULL;
    TEST_ASSERT_TRUE(looks > 100U);
    TEST_ASSERT_EQUAL_UINT16(1U, id);
    works();
}

/*
 * ****************************************************************************************************
 * The rest
 * ****************************************************************************************************
*/

static void test_delete_and_count(void)
{
    uint16_t total = 1000U;

    begin();
    good(r308_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT16(0U, total);

    memset(templates, 3, 300U);
    good(r308_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT16(300U, total);

    good(r308_delete(&fp, 299U));
    TEST_ASSERT_EQUAL_UINT8(NOBODY, templates[299]);
    TEST_ASSERT_EQUAL_UINT16(299U, count());
    good(r308_delete(&fp, 299U));
    good(r308_delete(&fp, 0U));
    TEST_ASSERT_EQUAL_UINT8(NOBODY, templates[0]);
    TEST_ASSERT_EQUAL_UINT16(298U, count());

    good(r308_delete_all(&fp));
    TEST_ASSERT_EQUAL_UINT16(0U, count());

    total   = 1000U;
    refuse  = 0x1DU;
    refusal = 0x01U;
    is(R308_ERR_ANSWER, r308_get_count(&fp, &total));
    TEST_ASSERT_EQUAL_UINT16(1000U, total);
    refuse  = 0x0CU;
    refusal = 0x10U;
    is(R308_ERR_MODULE, r308_delete(&fp, 1U));
    refuse  = 0x0DU;
    refusal = 0x11U;
    is(R308_ERR_MODULE, r308_delete_all(&fp));
    works();
}

/*
 * ****************************************************************************************************
 * Faults on the line
 * ****************************************************************************************************
*/

/* Every byte of every answer of an identification goes wrong in every way. */
static void test_faults(void)
{
    static const fault_t kinds[] = { BAD_BIT, LOST_BYTE, LOST_ANSWER, OVERRUN };
    static const uint8_t sizes[] = { 12U, 12U, 16U };

    for (uint32_t kind = 0U; kind < 4U; kind++)
    {
        for (uint32_t at = 0U; at < 3U; at++)
        {
            for (uint32_t byte = 0U; byte < sizes[at]; byte++)
            {
                uint16_t   id = 1000U;
                r308_err_t err;

                setUp();
                begin();
                templates[3] = 4U;
                glass        = 4U;
                fault        = kinds[kind];
                fault_at     = at;
                where        = byte;
                err          = r308_identify(&fp, &id, 1000U);

                switch (kinds[kind])
                {
                    case BAD_BIT:
                        /* Up to its length, it does not look like an answer. */
                        is((byte < 9U) ? R308_ERR_TIMEOUT : R308_ERR_ANSWER, err);
                        break;
                    case OVERRUN:
                        /* All of the answer was there before. */
                        is((byte < (sizes[at] - 1U)) ? R308_ERR_UART : R308_ERR_NONE, err);
                        break;
                    default:
                        is(R308_ERR_TIMEOUT, err);
                        break;
                }

                TEST_ASSERT_EQUAL_UINT16((err == R308_ERR_NONE) ? 3U : 1000U, id);

                /* The rest of the answer, through which the module does not listen. */
                spend(5U * MS);
                works();
            }
        }
    }
}

static void test_bytes_in_front_of_an_answer(void)
{
    for (uint32_t many = 1U; many <= 48U; many++)
    {
        for (uint32_t at = 0U; at < 3U; at++)
        {
            uint16_t id = 1000U;

            setUp();
            begin();
            templates[1] = 4U;
            glass        = 4U;
            fault        = STRAY;
            fault_at     = at;
            where        = many;
            good(r308_identify(&fp, &id, 1000U));
            TEST_ASSERT_EQUAL_UINT16(1U, id);
            works();
        }
    }

    /* More than there is room for. */
    clear();
    fault    = STRAY;
    fault_at = 0U;
    where    = 100U;
    is(R308_ERR_UART, r308_delete(&fp, 1U));
    spend(50U * MS);
    works();
}

/* A loop that comes much too late still sees what is wrong. */
static void test_a_late_look_at_a_bad_answer(void)
{
    uint16_t id = 1000U;

    begin();
    fault = BAD_BIT;
    where = 9U;
    good(r308_identify_nb(&fp, &id, 1000U));
    spend(6000U * MS);
    is(R308_ERR_ANSWER, r308_process(&fp));
    works();
}

/* The first bytes of an answer with a length that cannot be. */
static void test_a_length_that_cannot_be(void)
{
    static const uint16_t lengths[] = { 0U, 1U, 2U, 20U, 255U, 0x0103U, 0xFFFFU };

    for (uint32_t i = 0U; i < 7U; i++)
    {
        setUp();
        begin();
        think = 0U;
        say(0U, 0U, 0U, 0U);
        queue[0][7] = (uint8_t)(lengths[i] >> 8U);
        queue[0][8] = (uint8_t)lengths[i];
        stale       = 1U;
        think       = 3000U;
        good(r308_delete(&fp, 1U));
        works();
    }
}

/*
 * ****************************************************************************************************
 * Arguments, and all of it together
 * ****************************************************************************************************
*/

#define EXPECT_ASSERT(call)                         \
    do                                              \
    {                                               \
        assert_expected = true;                     \
        if (setjmp(assert_jump) == 0)               \
        {                                           \
            (void)(call);                           \
            assert_expected = false;                \
            TEST_FAIL_MESSAGE("no assert: " #call); \
        }                                           \
        assert_expected = false;                    \
    }                                               \
    while (false)

static void test_a_null_is_stopped(void)
{
    uint16_t id = 0U;

    begin();
    EXPECT_ASSERT(r308_init(NULL, &uart));
    EXPECT_ASSERT(r308_init(&fp, NULL));
    EXPECT_ASSERT(r308_wake(NULL));
    EXPECT_ASSERT(r308_identify(NULL, &id, 0U));
    EXPECT_ASSERT(r308_identify(&fp, NULL, 0U));
    EXPECT_ASSERT(r308_verify(NULL, 1U, 0U));
    EXPECT_ASSERT(r308_enroll(NULL, 1U, 0U));
    EXPECT_ASSERT(r308_identify_nb(NULL, &id, 0U));
    EXPECT_ASSERT(r308_identify_nb(&fp, NULL, 0U));
    EXPECT_ASSERT(r308_verify_nb(NULL, 1U, 0U));
    EXPECT_ASSERT(r308_enroll_nb(NULL, 1U, 0U));
    EXPECT_ASSERT(r308_process(NULL));
    EXPECT_ASSERT((r308_cancel(NULL), 0));
    EXPECT_ASSERT(r308_delete(NULL, 1U));
    EXPECT_ASSERT(r308_delete_all(NULL));
    EXPECT_ASSERT(r308_get_count(NULL, &id));
    EXPECT_ASSERT(r308_get_count(&fp, NULL));
}

/* A long day at a door, bare metal and with an RTOS, against what the module has. */
static void test_a_long_day(void)
{
    for (uint32_t day = 0U; day < 2U; day++)
    {
        setUp();
        has_rtos = (day == 1U);
        begin();

        for (uint32_t i = 0U; i < 400U; i++)
        {
            uint16_t id     = 1000U;
            uint16_t target = (uint16_t)(250U + any(6U));
            uint8_t  finger = (uint8_t)(1U + any(8U));
            uint16_t known  = find(finger, 0U, size);
            bool     late   = (any(6U) == 0U);

            clear();
            leaves();
            reaction = (20U + any(60U)) * MS;

            switch (any(5U))
            {
                case 0U:
                    memset(hand, finger, sizeof(hand));
                    is(((known == NONE) || (known == target)) ? R308_ERR_NONE : R308_ERR_DUPLICATE,
                       r308_enroll(&fp, target, 500U));
                    TEST_ASSERT_TRUE((templates[target] == finger) || (known != NONE));
                    break;

                case 1U:
                    comes(finger, late ? 900U : any(300U), 150U + any(100U));
                    is(late ? R308_ERR_NO_FINGER
                            : ((templates[target] == finger) ? R308_ERR_NONE : R308_ERR_NO_MATCH),
                       r308_verify(&fp, target, 500U));
                    break;

                case 2U:
                    good(r308_delete(&fp, target));
                    TEST_ASSERT_EQUAL_UINT8(NOBODY, templates[target]);
                    break;

                default:
                    comes(finger, late ? 900U : any(300U), 150U + any(100U));
                    is(late ? R308_ERR_NO_FINGER
                            : ((known != NONE) ? R308_ERR_NONE : R308_ERR_NO_MATCH),
                       r308_identify(&fp, &id, 500U));
                    TEST_ASSERT_EQUAL_UINT16((!late && (known != NONE)) ? known : 1000U, id);
                    break;
            }
        }

        works();
    }
}

int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_init_finds_the_module_and_asks_what_it_holds);
    RUN_TEST(test_packets_are_as_the_manual_has_them);
    RUN_TEST(test_init_waits_for_a_module_that_starts);
    RUN_TEST(test_init_gives_up_and_can_be_called_again);
    RUN_TEST(test_init_takes_500_when_nothing_else_is_said);
    RUN_TEST(test_init_with_a_password);
    RUN_TEST(test_init_does_not_take_an_old_answer_for_its_own);
    RUN_TEST(test_init_refuses_a_uart_that_does_not_fit);
    RUN_TEST(test_init_says_that_there_is_no_mutex);
    RUN_TEST(test_bytes_from_before_the_first_command_do_no_harm);
    RUN_TEST(test_other_baud_rates);
    RUN_TEST(test_the_uart_interrupt_is_off);
    RUN_TEST(test_the_uart_refuses);
    RUN_TEST(test_identify);
    RUN_TEST(test_identify_a_stranger);
    RUN_TEST(test_a_bad_touch);
    RUN_TEST(test_a_picture_that_fails);
    RUN_TEST(test_nobody_comes);
    RUN_TEST(test_for_ever);
    RUN_TEST(test_verify);
    RUN_TEST(test_a_slow_module);
    RUN_TEST(test_enroll);
    RUN_TEST(test_enroll_an_id_again);
    RUN_TEST(test_the_time_is_for_each_touch);
    RUN_TEST(test_enroll_with_bad_touches);
    RUN_TEST(test_enroll_with_two_fingers);
    RUN_TEST(test_enroll_with_nobody);
    RUN_TEST(test_enroll_says_what_the_module_says);
    RUN_TEST(test_cancel_from_another_thread);
    RUN_TEST(test_cancel_at_every_prompt);
    RUN_TEST(test_a_cancel_around_the_finger);
    RUN_TEST(test_a_cancel_with_nothing_to_end);
    RUN_TEST(test_the_module_goes_away);
    RUN_TEST(test_jobs);
    RUN_TEST(test_one_job_at_a_time);
    RUN_TEST(test_two_threads_begin_at_once);
    RUN_TEST(test_the_time_in_full);
    RUN_TEST(test_process_from_another_thread_leaves_a_waiting_call_alone);
    RUN_TEST(test_delete_and_count);
    RUN_TEST(test_faults);
    RUN_TEST(test_bytes_in_front_of_an_answer);
    RUN_TEST(test_a_late_look_at_a_bad_answer);
    RUN_TEST(test_a_length_that_cannot_be);
    RUN_TEST(test_a_null_is_stopped);
    RUN_TEST(test_a_long_day);

    return UNITY_END();
}
