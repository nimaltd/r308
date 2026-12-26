/**
 * @file        r308.h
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

#ifndef R308_H
#define R308_H

/*
 * ****************************************************************************************************
 * Includes
 * ****************************************************************************************************
*/

#include <stdbool.h>
#include <stdint.h>

#include "main.h"
#include "osal.h"
#include "r308_version.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*
 * ****************************************************************************************************
 * Macros
 * ****************************************************************************************************
*/

/** Room for the longest command, and for the longest answer behind some that come late. */
#define R308_TX_SIZE            17U
#define R308_RX_SIZE            64U

/*
 * ****************************************************************************************************
 * Types
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief What a call returns. The numbers are those of sm25, and the missing ones are errors that
 *        only an SM25 has.
 */
typedef enum
{
    R308_ERR_NONE      = 0,  /**< Done, or a job was started.                                 */
    R308_ERR_INVALID   = 1,  /**< No init, a UART that does not fit, or an id out of range.   */
    R308_ERR_BUSY      = 2,  /**< A job runs.                                                 */
    R308_ERR_UART      = 3,  /**< The command did not go out, or the reception broke off.     */
    R308_ERR_TIMEOUT   = 4,  /**< The module does not answer.                                 */
    R308_ERR_ANSWER    = 5,  /**< A command or an answer with a bit wrong.                    */
    R308_ERR_MUTEX     = 6,  /**< The RTOS could not create or take the mutex.                */
    R308_ERR_MODULE    = 7,  /**< The module failed, or it has a password.                    */
    R308_ERR_NO_FINGER = 8,  /**< Nobody touched it in time, or let go of it.                 */
    R308_ERR_CANCELLED = 9,  /**< r308_cancel() ended it.                                     */
    R308_ERR_IMAGE     = 10, /**< The finger was not well on the glass, or too dirty or dry.  */
    R308_ERR_NO_MATCH  = 11, /**< Not one of the fingers, or not the one of that id.          */
    R308_ERR_DUPLICATE = 14, /**< The finger is there already, under another id.              */
    R308_ERR_MISMATCH  = 15, /**< The two touches do not make one finger.                     */

} r308_err_t;

/*****************************************************************************************************/
/**
 * @brief What a person has to do next, while a finger is enrolled.
 */
typedef enum
{
    R308_PROMPT_PUT   = 0, /**< Put the finger on the glass.                              */
    R308_PROMPT_LIFT  = 1, /**< Take it off.                                              */
    R308_PROMPT_AGAIN = 2, /**< That touch was no good. Take it off. Another PUT follows. */

} r308_prompt_t;

/*****************************************************************************************************/
/**
 * @brief What the library keeps for itself. Not yours to read or to change.
 */
typedef struct
{
    UART_HandleTypeDef *huart;           /**< The UART. NULL until r308_init() has worked.     */
    osal_mutex_t       mutex;            /**< Lets one waiting call have the module at a time. */
    uint16_t           *answer;          /**< Where the number goes, in the caller's memory.   */
    uint32_t           limit;            /**< The time for a touch, or for a single command.   */
    uint32_t           start;            /**< HAL_GetTick() when the wait for a touch began.   */
    uint32_t           sent;             /**< HAL_GetTick() when the last command went out.    */
    uint16_t           capacity;         /**< How many fingers the module holds.               */
    uint16_t           job;              /**< What the job is for.                             */
    uint16_t           id;               /**< The id it is about.                              */
    __IO uint8_t       step;             /**< What it is doing.                                */
    uint8_t            touch;            /**< Which touch of an enrolment, 1 or 2.             */
    uint8_t            expected;         /**< The length in the answer to the last command.    */
    __IO bool          waited;           /**< The job is one a call waits for.                 */
    __IO bool          cancel;           /**< r308_cancel() was called.                        */
    r308_err_t         result;           /**< How the last job ended.                          */
    uint8_t            tx[R308_TX_SIZE]; /**< The command.                                     */
    uint8_t            rx[R308_RX_SIZE]; /**< What came in since.                              */

} r308_priv_t;

/*****************************************************************************************************/
/**
 * @brief An R308. Declare one for each and hand it to r308_init().
 */
typedef struct
{
    r308_priv_t priv; /**< The library's own. */

} r308_t;

/*
 * ****************************************************************************************************
 * Public function prototypes
 * ****************************************************************************************************
*/

/*****************************************************************************************************/
/**
 * @brief Set up the module on a UART, and wait until it is there.
 */
r308_err_t r308_init(r308_t *handle, UART_HandleTypeDef *huart);

/*****************************************************************************************************/
/**
 * @brief Get ready again after the module had its power back.
 */
r308_err_t r308_wake(r308_t *handle);

/*****************************************************************************************************/
/**
 * @brief Wait for a finger, and find out whose it is.
 */
r308_err_t r308_identify(r308_t *handle, uint16_t *id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief Wait for a finger, and find out if it is the one of an id.
 */
r308_err_t r308_verify(r308_t *handle, uint16_t id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief Take a new finger under an id, with two touches. r308_prompt_cb() says what to do.
 */
r308_err_t r308_enroll(r308_t *handle, uint16_t id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief r308_identify() as a job. Returns at once, and r308_process() moves it on.
 */
r308_err_t r308_identify_nb(r308_t *handle, uint16_t *id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief r308_verify() as a job. Returns at once, and r308_process() moves it on.
 */
r308_err_t r308_verify_nb(r308_t *handle, uint16_t id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief r308_enroll() as a job. Returns at once, and r308_process() moves it on.
 */
r308_err_t r308_enroll_nb(r308_t *handle, uint16_t id, uint32_t timeout_ms);

/*****************************************************************************************************/
/**
 * @brief Move the job on, and say how it goes: R308_ERR_BUSY while it runs, then how it ended.
 */
r308_err_t r308_process(r308_t *handle);

/*****************************************************************************************************/
/**
 * @brief End the wait for a finger, from any thread or interrupt.
 */
void r308_cancel(r308_t *handle);

/*****************************************************************************************************/
/**
 * @brief Forget the finger of an id.
 */
r308_err_t r308_delete(r308_t *handle, uint16_t id);

/*****************************************************************************************************/
/**
 * @brief Forget every finger.
 */
r308_err_t r308_delete_all(r308_t *handle);

/*****************************************************************************************************/
/**
 * @brief How many fingers the module knows.
 */
r308_err_t r308_get_count(r308_t *handle, uint16_t *count);

/*****************************************************************************************************/
/**
 * @brief Tell the person what to do. Does nothing until you write your own.
 */
void r308_prompt_cb(r308_t *handle, r308_prompt_t prompt);

#ifdef __cplusplus
}
#endif

#endif /* R308_H */
