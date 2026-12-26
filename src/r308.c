/**
 * @file        r308.c
 * @brief       R308 and R307 fingerprint modules on a UART, on the STM32 HAL.
 *
 * @author      Nima Askari (NimaLTD)
 * @website     https://nimaltd.com
 * @email       nima.askari@gmail.com
 * @github      https://www.github.com/nimaltd
 * @linkedin    https://www.linkedin.com/in/nimaltd
 * @youtube     https://www.youtube.com/@nimaltd
 * @instagram   https://instagram.com/github.nimaltd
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

#include "r308.h"

#include <stddef.h>
#include <string.h>

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/* The commands. */
#define R308_CMD_IMAGE          0x01U
#define R308_CMD_FEATURES       0x02U
#define R308_CMD_SEARCH         0x04U
#define R308_CMD_MERGE          0x05U
#define R308_CMD_STORE          0x06U
#define R308_CMD_DELETE         0x0CU
#define R308_CMD_DELETE_ALL     0x0DU
#define R308_CMD_SETTINGS       0x0FU
#define R308_CMD_PASSWORD       0x13U
#define R308_CMD_COUNT          0x1DU

/* A job is one of the commands, or one of these, which take several. */
#define R308_JOB_IDENTIFY       0x0100U
#define R308_JOB_VERIFY         0x0101U
#define R308_JOB_ENROLL         0x0102U

/* A packet, high byte first: a header, the module's address, the kind of the packet, the
   length of what follows, that, and the sum of everything from the kind on. The content of
   an answer starts with its code. */
#define R308_AT_KIND            6U
#define R308_AT_LENGTH          7U
#define R308_AT_CONTENT         9U
#define R308_KIND_COMMAND       0x01U
#define R308_SUM_SIZE           2U

/* The lengths in the answers: the code and the sum, and what comes between the two. */
#define R308_LENGTH_CODE        3U
#define R308_LENGTH_COUNT       5U
#define R308_LENGTH_SEARCH      7U
#define R308_LENGTH_SETTINGS    19U

/* The one code that needs more than the name of an error. */
#define R308_CODE_NO_FINGER     0x02U

/* Where the module's settings have the number of fingers it holds. */
#define R308_AT_CAPACITY        5U

/* What the largest R308 holds, for a module that does not tell. */
#define R308_CAPACITY           500U

/* 17 bytes need 3 ms at 57600 baud and 18 at 9600. Longer means that the UART's
   interrupt does not come. */
#define R308_SEND_MS            100U

/* The module's own time for a command. A search through all of its fingers takes up to
   1 s. */
#define R308_ANSWER_MS          5000U

/* Is it there: how long for one try, and for all of them. After power on the module
   needs 300 ms. */
#define R308_TRY_MS             200U
#define R308_START_MS           1000U

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief What a job is doing. From R308_STEP_SINGLE on, a command is out.
 */
typedef enum
{
    R308_STEP_IDLE     = 0, /**< Nothing: no job.                                     */
    R308_STEP_CLAIMED  = 1, /**< Nothing: a call has the module and fills its job in. */
    R308_STEP_SINGLE   = 2, /**< The only command of a job.                           */
    R308_STEP_IMAGE    = 3, /**< It looks for a finger on the glass.                  */
    R308_STEP_FEATURES = 4, /**< It works out what is special about the finger.       */
    R308_STEP_SEARCH   = 5, /**< It searches for it.                                  */
    R308_STEP_LIFT     = 6, /**< It looks if the finger is gone.                      */
    R308_STEP_MERGE    = 7, /**< It makes one finger of two touches.                  */
    R308_STEP_STORE    = 8, /**< It keeps the finger.                                 */

} r308_step_t;

/*
 * ****************************************************************************************************
 * Constants
 * ****************************************************************************************************
*/

/* The header and the address every module ships with, and the kind of an answer. */
static const uint8_t r308_head[] = { 0xEFU, 0x01U, 0xFFU, 0xFFU, 0xFFU, 0xFFU, 0x07U };

/*
 * ****************************************************************************************************
 * Private function prototypes
 * ****************************************************************************************************
*/

static r308_err_t r308_connect(r308_t *handle);
static r308_err_t r308_run(r308_t *handle, uint16_t job, uint16_t id, uint16_t *answer,
                           uint32_t timeout_ms);
static r308_err_t r308_ask(r308_t *handle, uint16_t job, uint16_t id, uint16_t *answer,
                           uint32_t timeout_ms);
static r308_err_t r308_start(r308_t *handle, uint16_t job, uint16_t id, uint16_t *answer,
                             uint32_t timeout_ms, bool waited);
static bool       r308_claim(r308_t *handle, bool waited);
static r308_err_t r308_advance(r308_t *handle, bool waited);
static r308_err_t r308_move(r308_t *handle);
static r308_err_t r308_take(r308_t *handle, const uint8_t **answer);
static r308_err_t r308_judge(r308_t *handle, const uint8_t *answer);
static void       r308_prompt(r308_t *handle, r308_prompt_t prompt);
static r308_err_t r308_look(r308_t *handle, r308_step_t step);
static r308_err_t r308_next(r308_t *handle, r308_step_t step, uint8_t command);
static uint16_t   r308_fill(r308_t *handle, uint8_t command);
static void       r308_end(r308_t *handle, r308_err_t result);
static r308_err_t r308_error(uint8_t code);
static uint16_t   r308_sum(const uint8_t *packet);
static void       r308_put(uint8_t *bytes, uint16_t value);
static uint16_t   r308_get(const uint8_t *bytes);

/*
 * ****************************************************************************************************
 * Public function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up the module on a UART, and wait until it is there. Not from an interrupt.
 *
 * @param[out] handle  Handle to set up.
 * @param[in]  huart   A UART for this alone, set up by CubeMX: 57600 baud as the module ships, 8
 *                     bits, no parity, with its global interrupt on.
 * @return R308_ERR_NONE, R308_ERR_INVALID for a UART that does not fit, R308_ERR_TIMEOUT when no
 *         module answers for a second, or what else went wrong. After an error it may be called again.
 */
r308_err_t r308_init(r308_t *handle, UART_HandleTypeDef *huart)
{
    r308_err_t err = R308_ERR_INVALID;

    assert_param(handle != NULL);
    assert_param(huart != NULL);

    /* No UART marks the handle as not set up, and every call refuses it. */
    handle->priv.huart    = NULL;
    handle->priv.capacity = R308_CAPACITY;
    handle->priv.step     = (uint8_t)R308_STEP_IDLE;
    handle->priv.result   = R308_ERR_INVALID;

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        /* No baud rate: CubeMX's init comes later. */
        if ((huart->Init.BaudRate == 0U) || (huart->Init.WordLength != UART_WORDLENGTH_8B) ||
            (huart->Init.Parity != UART_PARITY_NONE))
        {
            break;
        }

#ifdef UART_FIFOMODE_ENABLE
        /* With the FIFO on, the HAL looks at the bytes only when enough of them are
           there, and the end of an answer would stay in it. */
        (void)HAL_UARTEx_DisableFifoMode(huart);
#endif

        handle->priv.huart = huart;
        err                = r308_connect(handle);

        /* The mutex last, so after an error there is none that a second try would leak. */
        if ((err == R308_ERR_NONE) && (osal_mutex_create(&handle->priv.mutex) != OSAL_ERR_NONE))
        {
            err = R308_ERR_MUTEX;
        }

        if (err != R308_ERR_NONE)
        {
            handle->priv.huart = NULL;
        }
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Get ready again after the module had its power back. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from r308_init().
 * @return R308_ERR_NONE, R308_ERR_TIMEOUT when it does not answer for a second, or what else went
 *         wrong.
 */
r308_err_t r308_wake(r308_t *handle)
{
    r308_err_t err = R308_ERR_INVALID;

    assert_param(handle != NULL);

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if (handle->priv.huart == NULL)
        {
            break;
        }

        if (osal_mutex_lock(&handle->priv.mutex, HAL_MAX_DELAY) != OSAL_ERR_NONE)
        {
            err = R308_ERR_MUTEX;
            break;
        }

        err = r308_connect(handle);
        osal_mutex_unlock(&handle->priv.mutex);
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Wait for a finger, and find out whose it is. Not from an interrupt.
 *
 * @param[in,out] handle      Handle from r308_init().
 * @param[out]    id          The id it was enrolled under. Untouched after an error.
 * @param[in]     timeout_ms  How long to wait for a finger. HAL_MAX_DELAY waits for ever.
 * @return R308_ERR_NONE, R308_ERR_NO_MATCH for a stranger, R308_ERR_NO_FINGER when nobody came, or
 *         what else went wrong.
 */
r308_err_t r308_identify(r308_t *handle, uint16_t *id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);
    assert_param(id != NULL);

    return r308_run(handle, R308_JOB_IDENTIFY, 0U, id, timeout_ms);
}

/*****************************************************************************************************/
/**
 * @brief Wait for a finger, and find out if it is the one of an id. Not from an interrupt.
 *
 * @param[in,out] handle      Handle from r308_init().
 * @param[in]     id          The id.
 * @param[in]     timeout_ms  How long to wait for a finger. HAL_MAX_DELAY waits for ever.
 * @return R308_ERR_NONE when it is, R308_ERR_NO_MATCH for another or for an id with no finger,
 *         R308_ERR_NO_FINGER when nobody came, or what else went wrong.
 */
r308_err_t r308_verify(r308_t *handle, uint16_t id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);

    return r308_run(handle, R308_JOB_VERIFY, id, NULL, timeout_ms);
}

/*****************************************************************************************************/
/**
 * @brief Take a new finger under an id, with two touches. Not from an interrupt.
 *
 * @param[in,out] handle      Handle from r308_init().
 * @param[in]     id          The id, from 0 up. The finger that has it is replaced.
 * @param[in]     timeout_ms  How long to wait for each touch. HAL_MAX_DELAY waits for ever.
 * @return R308_ERR_NONE once the module has it, or the R308_ERR_ value that says what went wrong.
 */
r308_err_t r308_enroll(r308_t *handle, uint16_t id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);

    return r308_run(handle, R308_JOB_ENROLL, id, NULL, timeout_ms);
}

/*****************************************************************************************************/
/**
 * @brief r308_identify() as a job. Returns at once, and r308_process() moves it on.
 *
 * id must stay where it is until r308_process() returns something other than R308_ERR_BUSY.
 *
 * @param[in,out] handle      Handle from r308_init().
 * @param[out]    id          The id it was enrolled under. Untouched after an error.
 * @param[in]     timeout_ms  How long to wait for a finger. HAL_MAX_DELAY waits for ever.
 * @return R308_ERR_NONE once started, R308_ERR_BUSY when another job runs, or what went wrong.
 */
r308_err_t r308_identify_nb(r308_t *handle, uint16_t *id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);
    assert_param(id != NULL);

    return r308_start(handle, R308_JOB_IDENTIFY, 0U, id, timeout_ms, false);
}

/*****************************************************************************************************/
/**
 * @brief r308_verify() as a job. Returns at once, and r308_process() moves it on.
 *
 * @param[in,out] handle      Handle from r308_init().
 * @param[in]     id          The id.
 * @param[in]     timeout_ms  How long to wait for a finger. HAL_MAX_DELAY waits for ever.
 * @return R308_ERR_NONE once started, R308_ERR_BUSY when another job runs, or what went wrong.
 */
r308_err_t r308_verify_nb(r308_t *handle, uint16_t id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);

    return r308_start(handle, R308_JOB_VERIFY, id, NULL, timeout_ms, false);
}

/*****************************************************************************************************/
/**
 * @brief r308_enroll() as a job. Returns at once, and r308_process() moves it on.
 *
 * @param[in,out] handle      Handle from r308_init().
 * @param[in]     id          The id, from 0 up. The finger that has it is replaced.
 * @param[in]     timeout_ms  How long to wait for each touch. HAL_MAX_DELAY waits for ever.
 * @return R308_ERR_NONE once started, R308_ERR_BUSY when another job runs, or what went wrong.
 */
r308_err_t r308_enroll_nb(r308_t *handle, uint16_t id, uint32_t timeout_ms)
{
    assert_param(handle != NULL);

    return r308_start(handle, R308_JOB_ENROLL, id, NULL, timeout_ms, false);
}

/*****************************************************************************************************/
/**
 * @brief Move the job on, and say how it goes. Call it from the thread that started the job.
 *
 * @param[in,out] handle  Handle from r308_init().
 * @return R308_ERR_BUSY while the job runs, then how it ended: R308_ERR_NONE when it worked. Asked
 *         again, it says the same until the next job.
 */
r308_err_t r308_process(r308_t *handle)
{
    assert_param(handle != NULL);

    return r308_advance(handle, false);
}

/*****************************************************************************************************/
/**
 * @brief End the wait for a finger, from any thread or interrupt.
 *
 * Returns at once. The job itself ends a little later, with R308_ERR_CANCELLED, or with what it
 * found when the finger came just before.
 *
 * @param[in,out] handle  Handle from r308_init().
 */
void r308_cancel(r308_t *handle)
{
    assert_param(handle != NULL);

    /* The next job clears it, so with none it is forgotten. */
    handle->priv.cancel = true;
}

/*****************************************************************************************************/
/**
 * @brief Forget the finger of an id. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from r308_init().
 * @param[in]     id      The id. One with no finger is no error.
 * @return R308_ERR_NONE, or the R308_ERR_ value that says what went wrong.
 */
r308_err_t r308_delete(r308_t *handle, uint16_t id)
{
    assert_param(handle != NULL);

    return r308_run(handle, R308_CMD_DELETE, id, NULL, R308_ANSWER_MS);
}

/*****************************************************************************************************/
/**
 * @brief Forget every finger. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from r308_init().
 * @return R308_ERR_NONE, or the R308_ERR_ value that says what went wrong.
 */
r308_err_t r308_delete_all(r308_t *handle)
{
    assert_param(handle != NULL);

    return r308_run(handle, R308_CMD_DELETE_ALL, 0U, NULL, R308_ANSWER_MS);
}

/*****************************************************************************************************/
/**
 * @brief How many fingers the module knows. Not from an interrupt.
 *
 * @param[in,out] handle  Handle from r308_init().
 * @param[out]    count   The number. Untouched after an error.
 * @return R308_ERR_NONE, or the R308_ERR_ value that says what went wrong.
 */
r308_err_t r308_get_count(r308_t *handle, uint16_t *count)
{
    assert_param(handle != NULL);
    assert_param(count != NULL);

    return r308_run(handle, R308_CMD_COUNT, 0U, count, R308_ANSWER_MS);
}

/*****************************************************************************************************/
/**
 * @brief Tell the person what to do. Does nothing until you write your own.
 *
 * Comes from inside r308_enroll(), or from r308_enroll_nb() and r308_process(). Of this library it
 * may call r308_cancel() alone.
 *
 * @param[in] handle  The module.
 * @param[in] prompt  What to do.
 */
__weak void r308_prompt_cb(r308_t *handle, r308_prompt_t prompt)
{
    (void)handle;
    (void)prompt;
}

/*
 * ****************************************************************************************************
 * Private function implementations
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Wait until the module is there, and ask how many fingers it holds.
 *
 * @param[in,out] handle  Handle with its UART, which nobody else uses now.
 * @return R308_ERR_NONE, or what went wrong in the last try.
 */
static r308_err_t r308_connect(r308_t *handle)
{
    r308_err_t err;
    uint16_t   capacity = 0U;
    uint32_t   start    = HAL_GetTick();

    do
    {
        err = r308_ask(handle, R308_CMD_PASSWORD, 0U, NULL, R308_TRY_MS);
    }
    while ((err != R308_ERR_NONE) && (err != R308_ERR_MODULE) && (err != R308_ERR_BUSY) &&
           ((HAL_GetTick() - start) < R308_START_MS));

    /* The manuals do not agree on the password a module ships with. One that still has it
       refuses a wrong one here, and does everything else all the same. Twice, because it may
       still be busy with a password when the STM32 had a reset in the middle of a job. */
    for (uint32_t i = 0U; (i < 2U) && (capacity == 0U) &&
                          ((err == R308_ERR_NONE) || (err == R308_ERR_MODULE)); i++)
    {
        if (r308_ask(handle, R308_CMD_SETTINGS, 0U, &capacity, R308_TRY_MS) == R308_ERR_NONE)
        {
            err = R308_ERR_NONE;
        }
    }

    if (capacity != 0U)
    {
        handle->priv.capacity = capacity;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Do a job and wait for it, one thread after the other.
 *
 * @param[in,out] handle      Handle from r308_init().
 * @param[in]     job         A command, or an R308_JOB_ value.
 * @param[in]     id          The id it is about, or 0.
 * @param[out]    answer      Where the number in the answer goes, or NULL.
 * @param[in]     timeout_ms  The time for a touch, or for the answer to a single command.
 * @return How it ended.
 */
static r308_err_t r308_run(r308_t *handle, uint16_t job, uint16_t id, uint16_t *answer,
                           uint32_t timeout_ms)
{
    r308_err_t err = R308_ERR_INVALID;

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if (handle->priv.huart == NULL)
        {
            break;
        }

        if (osal_mutex_lock(&handle->priv.mutex, HAL_MAX_DELAY) != OSAL_ERR_NONE)
        {
            err = R308_ERR_MUTEX;
            break;
        }

        err = r308_ask(handle, job, id, answer, timeout_ms);
        osal_mutex_unlock(&handle->priv.mutex);
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Do a job and wait for it. Other threads run meanwhile.
 *
 * @param[in,out] handle      Handle with its UART.
 * @param[in]     job         A command, or an R308_JOB_ value.
 * @param[in]     id          The id it is about, or 0.
 * @param[out]    answer      Where the number in the answer goes, or NULL.
 * @param[in]     timeout_ms  The time for a touch, or for the answer to a single command.
 * @return How it ended.
 */
static r308_err_t r308_ask(r308_t *handle, uint16_t job, uint16_t id, uint16_t *answer,
                           uint32_t timeout_ms)
{
    r308_err_t err = r308_start(handle, job, id, answer, timeout_ms, true);

    /* A job refused started nothing, so there is nothing to wait for. */
    if (err == R308_ERR_NONE)
    {
        do
        {
            osal_pause();
            err = r308_advance(handle, true);
        }
        while (err == R308_ERR_BUSY);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Start a job.
 *
 * @param[in,out] handle      Handle from r308_init().
 * @param[in]     job         A command, or an R308_JOB_ value.
 * @param[in]     id          The id it is about, or 0.
 * @param[out]    answer      Where the number in the answer goes, or NULL.
 * @param[in]     timeout_ms  The time for a touch, or for the answer to a single command.
 * @param[in]     waited      true from a call that waits for it.
 * @return R308_ERR_NONE once started, or what went wrong.
 */
static r308_err_t r308_start(r308_t *handle, uint16_t job, uint16_t id, uint16_t *answer,
                             uint32_t timeout_ms, bool waited)
{
    r308_err_t err = R308_ERR_INVALID;

    /* Runs once. A check that fails breaks out to the one return at the end. */
    do
    {
        if ((handle->priv.huart == NULL) || (id >= handle->priv.capacity))
        {
            break;
        }

        if (!r308_claim(handle, waited))
        {
            err = R308_ERR_BUSY;
            break;
        }

        /* No break from here on: the module is taken, and r308_end() gives it back. */
        handle->priv.job    = job;
        handle->priv.id     = id;
        handle->priv.answer = answer;
        handle->priv.limit  = timeout_ms;
        handle->priv.start  = HAL_GetTick();
        handle->priv.touch  = 1U;

        if (job < R308_JOB_IDENTIFY)
        {
            err = r308_next(handle, R308_STEP_SINGLE, (uint8_t)job);
        }
        else
        {
            if (job == R308_JOB_ENROLL)
            {
                r308_prompt(handle, R308_PROMPT_PUT);
            }

            err = r308_look(handle, R308_STEP_IMAGE);
        }

        if (err == R308_ERR_BUSY)
        {
            err = R308_ERR_NONE;
        }
        else
        {
            r308_end(handle, err);
        }
    }
    while (false);

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Take the module for a new job, unless one has it.
 *
 * @param[in,out] handle  Handle from r308_init().
 * @param[in]     waited  true from a call that waits for its job.
 * @return true when the module is this caller's.
 */
static bool r308_claim(r308_t *handle, bool waited)
{
    bool     claimed = false;
    uint32_t primask = __get_PRIMASK();

    /* Two threads may ask at once, and only one may get it. */
    __disable_irq();

    if (handle->priv.step == (uint8_t)R308_STEP_IDLE)
    {
        handle->priv.step   = (uint8_t)R308_STEP_CLAIMED;
        handle->priv.waited = waited;
        handle->priv.cancel = false;
        claimed             = true;
    }

    __set_PRIMASK(primask);

    return claimed;
}

/*****************************************************************************************************/
/**
 * @brief Move the job on, if it is there and one of the caller's kind.
 *
 * @param[in,out] handle  Handle from r308_init().
 * @param[in]     waited  true from a call that waits for its own job.
 * @return R308_ERR_BUSY while a job runs, then how it ended.
 */
static r308_err_t r308_advance(r308_t *handle, bool waited)
{
    r308_err_t err  = R308_ERR_BUSY;
    uint8_t    step = handle->priv.step;

    if (step == (uint8_t)R308_STEP_IDLE)
    {
        err = handle->priv.result;
    }
    else if ((step != (uint8_t)R308_STEP_CLAIMED) && (handle->priv.waited == waited))
    {
        err = r308_move(handle);

        if (err != R308_ERR_BUSY)
        {
            r308_end(handle, err);
        }
    }
    else
    {
        /* Another thread waits for this one in a call of its own, and moves it on
           itself. */
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief See what has come of the command that is out.
 *
 * @param[in,out] handle  Handle with a job.
 * @return R308_ERR_BUSY when the job goes on, or how it ended.
 */
static r308_err_t r308_move(r308_t *handle)
{
    r308_err_t    err     = R308_ERR_BUSY;
    const uint8_t *answer = NULL;
    uint32_t      elapsed = HAL_GetTick() - handle->priv.sent;
    uint32_t      limit   = R308_ANSWER_MS;

    if (handle->priv.step == (uint8_t)R308_STEP_SINGLE)
    {
        limit = handle->priv.limit;
    }

    if (handle->priv.huart->gState != HAL_UART_STATE_READY)
    {
        /* Still on its way out. */
        if (elapsed > R308_SEND_MS)
        {
            err = R308_ERR_UART;
        }
    }
    else
    {
        /* First what is there: a loop that comes late may find its answer after the time
           for it. */
        err = r308_take(handle, &answer);

        if (err == R308_ERR_NONE)
        {
            err = r308_judge(handle, answer);
        }
        else if ((err == R308_ERR_BUSY) && (elapsed > limit))
        {
            err = R308_ERR_TIMEOUT;
        }
        else
        {
            /* More is to come, or it went wrong. */
        }
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Find the answer in what came in.
 *
 * @param[in]  handle  Handle that receives.
 * @param[out] answer  The content of it, which starts with its code.
 * @return R308_ERR_NONE with an answer, R308_ERR_BUSY while there is none, R308_ERR_ANSWER for one
 *         with a bit wrong, or R308_ERR_UART when the reception broke off.
 */
static r308_err_t r308_take(r308_t *handle, const uint8_t **answer)
{
    r308_err_t    err       = R308_ERR_BUSY;
    bool          receiving = (handle->priv.huart->RxState == HAL_UART_STATE_BUSY_RX);
    uint32_t      at        = 0U;
    uint32_t      have      = sizeof(handle->priv.rx) - handle->priv.huart->RxXferCount;
    uint32_t      length;
    const uint8_t *packet;

    /* The bytes are read after their number, never before. */
    __DMB();

    while ((err == R308_ERR_BUSY) && ((at + R308_AT_CONTENT) <= have))
    {
        packet = &handle->priv.rx[at];
        length = r308_get(&packet[R308_AT_LENGTH]);

        if ((memcmp(packet, r308_head, sizeof(r308_head)) != 0) || (length < R308_LENGTH_CODE) ||
            ((at + R308_AT_CONTENT + length) > have))
        {
            /* Noise, or an answer that is not all there yet. */
            at++;
        }
        else if (r308_get(&packet[R308_AT_CONTENT + length - R308_SUM_SIZE]) != r308_sum(packet))
        {
            err = R308_ERR_ANSWER;
        }
        else if ((length != handle->priv.expected) && (packet[R308_AT_CONTENT] == 0U))
        {
            /* A late one, to a command from before a reset of the STM32. Nothing in an
               answer says to which command it is, but its length does. */
            at += R308_AT_CONTENT + length;
        }
        else
        {
            *answer = &packet[R308_AT_CONTENT];
            err     = R308_ERR_NONE;
        }
    }

    /* The HAL gives up when a byte came before the last one was taken, or when the
       buffer is full. */
    if ((err == R308_ERR_BUSY) && !receiving)
    {
        err = R308_ERR_UART;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Judge an answer, and go on with the next command.
 *
 * @param[in,out] handle  Handle with a job.
 * @param[in]     answer  The content of the answer.
 * @return R308_ERR_BUSY when the job goes on, or how it ended.
 */
static r308_err_t r308_judge(r308_t *handle, const uint8_t *answer)
{
    r308_err_t err    = r308_error(answer[0]);
    uint16_t   value  = r308_get(&answer[1]);
    bool       enroll = (handle->priv.job == R308_JOB_ENROLL);

    /* An error that no case takes out of its way ends the job. */
    switch ((r308_step_t)handle->priv.step)
    {
        case R308_STEP_IMAGE:
            if (err == R308_ERR_NONE)
            {
                err = r308_next(handle, R308_STEP_FEATURES, R308_CMD_FEATURES);
            }
            else if (err == R308_ERR_NO_FINGER)
            {
                err = r308_look(handle, R308_STEP_IMAGE);
            }
            else
            {
                /* The end. */
            }
            break;

        case R308_STEP_FEATURES:
            if (enroll && (err == R308_ERR_IMAGE))
            {
                r308_prompt(handle, R308_PROMPT_AGAIN);
                err = r308_look(handle, R308_STEP_LIFT);
            }
            else if ((err == R308_ERR_NONE) && (handle->priv.touch == 2U))
            {
                err = r308_next(handle, R308_STEP_MERGE, R308_CMD_MERGE);
            }
            else if (err == R308_ERR_NONE)
            {
                err = r308_next(handle, R308_STEP_SEARCH, R308_CMD_SEARCH);
            }
            else
            {
                /* The end. */
            }
            break;

        case R308_STEP_SEARCH:
            if (!enroll)
            {
                if ((err == R308_ERR_NONE) && (handle->priv.answer != NULL))
                {
                    *handle->priv.answer = value;
                }
            }
            else if ((err == R308_ERR_NONE) && (value != handle->priv.id))
            {
                err = R308_ERR_DUPLICATE;
            }
            else if ((err == R308_ERR_NONE) || (err == R308_ERR_NO_MATCH))
            {
                /* A new one, or the one that this id has already. */
                handle->priv.touch = 2U;
                r308_prompt(handle, R308_PROMPT_LIFT);
                err = r308_look(handle, R308_STEP_LIFT);
            }
            else
            {
                /* The end. */
            }
            break;

        case R308_STEP_LIFT:
            if (answer[0] == R308_CODE_NO_FINGER)
            {
                r308_prompt(handle, R308_PROMPT_PUT);
                err = r308_look(handle, R308_STEP_IMAGE);
            }
            else if ((err == R308_ERR_NONE) || (err == R308_ERR_NO_FINGER))
            {
                /* Still there, with a good image or without. */
                err = r308_look(handle, R308_STEP_LIFT);
            }
            else
            {
                /* The end. */
            }
            break;

        case R308_STEP_MERGE:
            if (err == R308_ERR_NONE)
            {
                err = r308_next(handle, R308_STEP_STORE, R308_CMD_STORE);
            }
            break;

        default:
            /* The last command of a job, or its only one. */
            if ((err == R308_ERR_NONE) && (handle->priv.answer != NULL))
            {
                *handle->priv.answer = (handle->priv.job == R308_CMD_SETTINGS)
                                           ? r308_get(&answer[R308_AT_CAPACITY]) : value;
            }
            break;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Give the job the time for the next touch, and tell the person of it.
 *
 * @param[in,out] handle  Handle with an enrolment.
 * @param[in]     prompt  What to do.
 */
static void r308_prompt(r308_t *handle, r308_prompt_t prompt)
{
    handle->priv.start = HAL_GetTick();
    r308_prompt_cb(handle, prompt);
}

/*****************************************************************************************************/
/**
 * @brief Let the module look at the glass, unless the wait for a finger is over.
 *
 * @param[in,out] handle  Handle with a job.
 * @param[in]     step    R308_STEP_IMAGE to wait for a finger, or R308_STEP_LIFT to wait until it is
 *                        gone.
 * @return R308_ERR_BUSY, or how the job ended.
 */
static r308_err_t r308_look(r308_t *handle, r308_step_t step)
{
    r308_err_t err;

    if (handle->priv.cancel)
    {
        err = R308_ERR_CANCELLED;
    }
    else if ((HAL_GetTick() - handle->priv.start) > handle->priv.limit)
    {
        err = R308_ERR_NO_FINGER;
    }
    else
    {
        err = r308_next(handle, step, R308_CMD_IMAGE);
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Send the next command, with the receiver on before its answer can come.
 *
 * @param[in,out] handle   Handle with nothing on its way out.
 * @param[in]     step     What the job does with it.
 * @param[in]     command  The command.
 * @return R308_ERR_BUSY, or R308_ERR_UART when the UART does not take it.
 */
static r308_err_t r308_next(r308_t *handle, r308_step_t step, uint8_t command)
{
    r308_err_t         err    = R308_ERR_UART;
    UART_HandleTypeDef *huart = handle->priv.huart;
    uint16_t           size   = r308_fill(handle, command);

    /* It still waits for more of what the last answer could have been. */
    (void)HAL_UART_AbortReceive(huart);

    /* The module may have said something when it got its power, with nobody there to take
       it, and the HAL would give up at once. */
    __HAL_UART_CLEAR_OREFLAG(huart);

    handle->priv.sent = HAL_GetTick();

    if ((HAL_UART_Receive_IT(huart, handle->priv.rx, sizeof(handle->priv.rx)) == HAL_OK) &&
        (HAL_UART_Transmit_IT(huart, handle->priv.tx, size) == HAL_OK))
    {
        handle->priv.step = (uint8_t)step;
        err               = R308_ERR_BUSY;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief Write a command and what goes with it for this job, and how long its answer will be.
 *
 * @param[in,out] handle   Handle with a job.
 * @param[in]     command  The command.
 * @return The bytes to send.
 */
static uint16_t r308_fill(r308_t *handle, uint8_t command)
{
    uint8_t  *content = &handle->priv.tx[R308_AT_CONTENT];
    bool     one      = (handle->priv.job == R308_JOB_VERIFY);
    uint16_t len      = 1U;

    (void)memcpy(handle->priv.tx, r308_head, sizeof(r308_head));
    handle->priv.tx[R308_AT_KIND] = R308_KIND_COMMAND;
    handle->priv.expected         = R308_LENGTH_CODE;
    content[0]                    = command;

    switch (command)
    {
        case R308_CMD_FEATURES:
            /* The module has room for two touches. */
            content[1] = handle->priv.touch;
            len        = 2U;
            break;

        case R308_CMD_SEARCH:
            /* For the first touch, from an id on, through so many of them. */
            content[1] = 1U;
            r308_put(&content[2], one ? handle->priv.id : 0U);
            r308_put(&content[4], one ? 1U : handle->priv.capacity);
            len                   = 6U;
            handle->priv.expected = R308_LENGTH_SEARCH;
            break;

        case R308_CMD_STORE:
            /* The two merged are in the room of either. */
            content[1] = 1U;
            r308_put(&content[2], handle->priv.id);
            len = 4U;
            break;

        case R308_CMD_DELETE:
            /* From an id on, so many. */
            r308_put(&content[1], handle->priv.id);
            r308_put(&content[3], 1U);
            len = 5U;
            break;

        case R308_CMD_PASSWORD:
            r308_put(&content[1], 0U);
            r308_put(&content[3], 0U);
            len = 5U;
            break;

        case R308_CMD_SETTINGS:
            handle->priv.expected = R308_LENGTH_SETTINGS;
            break;

        case R308_CMD_COUNT:
            handle->priv.expected = R308_LENGTH_COUNT;
            break;

        default:
            /* Nothing goes with the others. */
            break;
    }

    r308_put(&handle->priv.tx[R308_AT_LENGTH], len + R308_SUM_SIZE);
    r308_put(&content[len], r308_sum(handle->priv.tx));

    return R308_AT_CONTENT + len + R308_SUM_SIZE;
}

/*****************************************************************************************************/
/**
 * @brief End a job, and give the module back.
 *
 * @param[in,out] handle  Handle from r308_init().
 * @param[in]     result  How it ended.
 */
static void r308_end(r308_t *handle, r308_err_t result)
{
    /* The receiver still waits for more. */
    (void)HAL_UART_Abort(handle->priv.huart);

    /* The step last: with it, another thread may begin. */
    handle->priv.result = result;
    handle->priv.step   = (uint8_t)R308_STEP_IDLE;
}

/*****************************************************************************************************/
/**
 * @brief Name one of the module's codes.
 *
 * @param[in] code  The code.
 * @return Its R308_ERR_ value.
 */
static r308_err_t r308_error(uint8_t code)
{
    r308_err_t err;

    switch (code)
    {
        case 0x00U:
            err = R308_ERR_NONE;
            break;

        case 0x01U: /* The command came with a bit wrong. */
            err = R308_ERR_ANSWER;
            break;

        case R308_CODE_NO_FINGER:
        case 0x03U: /* Something is there, and no image came of it. */
            err = R308_ERR_NO_FINGER;
            break;

        case 0x06U: /* Too messy.                 */
        case 0x07U: /* Too small, or too little.  */
        case 0x15U: /* Nothing to see in it.      */
            err = R308_ERR_IMAGE;
            break;

        case 0x09U:
            err = R308_ERR_NO_MATCH;
            break;

        case 0x0AU:
            err = R308_ERR_MISMATCH;
            break;

        case 0x0BU:
            err = R308_ERR_INVALID;
            break;

        default:
            err = R308_ERR_MODULE;
            break;
    }

    return err;
}

/*****************************************************************************************************/
/**
 * @brief The sum of a packet: its kind, its length and its content.
 *
 * @param[in] packet  The packet, with its length in it.
 * @return The sum.
 */
static uint16_t r308_sum(const uint8_t *packet)
{
    uint32_t sum = 0U;
    uint32_t end = (R308_AT_CONTENT + (uint32_t)r308_get(&packet[R308_AT_LENGTH])) - R308_SUM_SIZE;

    for (uint32_t i = R308_AT_KIND; i < end; i++)
    {
        sum += packet[i];
    }

    return (uint16_t)sum;
}

/*****************************************************************************************************/
/**
 * @brief Write a number as the module has it, high byte first.
 *
 * @param[out] bytes  Where its two bytes go.
 * @param[in]  value  The number.
 */
static void r308_put(uint8_t *bytes, uint16_t value)
{
    bytes[0] = (uint8_t)(value >> 8U);
    bytes[1] = (uint8_t)value;
}

/*****************************************************************************************************/
/**
 * @brief Read a number as the module has it, high byte first.
 *
 * @param[in] bytes  Its two bytes.
 * @return The number.
 */
static uint16_t r308_get(const uint8_t *bytes)
{
    return (uint16_t)(((uint16_t)bytes[0] << 8U) | bytes[1]);
}
