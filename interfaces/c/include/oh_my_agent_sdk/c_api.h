/*
 * Stable C ABI for the oh-my-agent-sdk C++ core.
 *
 * Rules:
 * - Opaque handles own their native objects; destroy exactly once.
 * - C++ exceptions never cross this boundary. Every fallible call returns an
 *   oms_error_code (0 == success) and fills an optional oms_error.
 * - Inputs are UTF-8 strings. Structured inputs and outputs are JSON text.
 * - Output strings are owned by the caller and released with oms_string_free.
 * - oms_error fields are released with oms_error_free.
 * - Callbacks return 0 on success; on failure they set *error_message using
 *   oms_alloc_string() and return non-zero.
 */
#ifndef OH_MY_AGENT_SDK_C_API_H
#define OH_MY_AGENT_SDK_C_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OMS_ABI_VERSION 1u

typedef enum oms_error_code {
  OMS_OK = 0,
  OMS_ERROR_HARNESS = 1,
  OMS_ERROR_TRANSPORT_CLOSED = 2,
  OMS_ERROR_VALIDATION = 3,
  OMS_ERROR_TIMEOUT = 4,
  OMS_ERROR_PROTOCOL = 5,
  OMS_ERROR_JSON_RPC = 6,
  OMS_ERROR_ARGUMENT = 7,
  OMS_ERROR_NOT_FOUND = 8,
  OMS_ERROR_CALLBACK = 9,
  OMS_ERROR_INTERNAL = 10
} oms_error_code;

typedef struct oms_error {
  int32_t code;
  int32_t jsonrpc_code;
  char *message;
  char *data_json;
} oms_error;

typedef struct oms_cancellation oms_cancellation;
typedef struct oms_client oms_client;
typedef struct oms_harness oms_harness;
typedef struct oms_session oms_session;
typedef struct oms_subscription oms_subscription;

const char *oms_version(void);
uint32_t oms_abi_version(void);
char *oms_alloc_string(const char *utf8);
void oms_string_free(char *value);
void oms_error_free(oms_error *error);

/* Cooperative cancellation handed to a user-question handler. */
int32_t oms_cancellation_is_set(const oms_cancellation *cancellation);
/* Wait up to timeout_seconds; returns 1 when cancelled, 0 on timeout. */
int32_t oms_cancellation_wait(const oms_cancellation *cancellation,
                              double timeout_seconds);
void oms_cancellation_set(oms_cancellation *cancellation);

typedef void (*oms_log_callback)(void *user_data, const char *line);
typedef int32_t (*oms_notification_callback)(void *user_data,
                                             const char *notification_json,
                                             char **error_message);
typedef int32_t (*oms_notification_filter_callback)(
    void *user_data, const char *notification_json, int32_t *out_matches,
    char **error_message);
typedef int32_t (*oms_user_question_callback)(
    void *user_data, const char *request_json,
    const oms_cancellation *cancellation, char **out_answer_json,
    char **error_message);

typedef struct oms_callbacks {
  void *user_data;
  oms_log_callback on_log;
  oms_user_question_callback on_user_question;
} oms_callbacks;

typedef struct oms_subscription_callbacks {
  void *user_data;
  oms_notification_filter_callback filter;
} oms_subscription_callbacks;

typedef struct oms_observer {
  void *user_data;
  oms_notification_callback on_notification;
  oms_notification_filter_callback filter;
  oms_subscription *subscription;
} oms_observer;

typedef struct oms_request_options {
  int32_t has_timeout;
  double timeout_seconds;
} oms_request_options;

/* ------------------------------------------------------------------ */
/* Runtime client                                                      */
/* ------------------------------------------------------------------ */

int32_t oms_client_create(const char *config_json,
                          const oms_callbacks *callbacks,
                          oms_client **out_client, oms_error *error);
void oms_client_destroy(oms_client *client);
int32_t oms_client_start(oms_client *client, oms_error *error);
void oms_client_close(oms_client *client);

/* options JSON: cwd, provider, model, reasoning_effort, max_tokens, approval_requests */
int32_t oms_client_initialize(oms_client *client, const char *options_json,
                              char **out_response_json, oms_error *error);
/* request JSON: session_id, content_blocks, time_zone */
int32_t oms_client_session_prompt(oms_client *client, const char *request_json,
                                  const oms_observer *observer,
                                  char **out_message_id_json, oms_error *error);
/* request JSON: session_id, permission_mode */
int32_t oms_client_resume_session(oms_client *client,
                                  const char *request_json, oms_error *error);
/* request JSON: session_id, content_blocks, time_zone */
int32_t oms_client_session_query(oms_client *client, const char *request_json,
                                 char **out_query_json, oms_error *error);
int32_t oms_client_get_working_directory(oms_client *client,
                                          const char *session_id,
                                          char **out_cwd_json,
                                          oms_error *error);
int32_t oms_client_set_working_directory(oms_client *client,
                                          const char *session_id,
                                          const char *path, char **out_cwd_json,
                                          oms_error *error);
int32_t oms_client_request(oms_client *client, const char *method,
                           const char *params_json,
                           const oms_request_options *options,
                           const oms_observer *observer, char **out_json,
                           oms_error *error);
int32_t oms_client_notify(oms_client *client, const char *method,
                          const char *params_json, oms_error *error);
int32_t oms_client_next_notification(oms_client *client, char **out_json,
                                     oms_error *error);
int32_t oms_client_subscription_create(
    oms_client *client, const char *session_id,
    const oms_subscription_callbacks *callbacks,
    oms_subscription **out_subscription, oms_error *error);
int32_t oms_subscription_next(oms_subscription *subscription,
                              int32_t has_timeout, double timeout_seconds,
                              char **out_json, oms_error *error);
int32_t oms_subscription_drain(oms_subscription *subscription,
                               const oms_notification_callback callback,
                               void *user_data, oms_error *error);
void oms_subscription_close(oms_subscription *subscription);
void oms_subscription_destroy(oms_subscription *subscription);
int32_t oms_client_next_request(oms_client *client, char **out_json,
                                oms_error *error);
int32_t oms_client_respond(oms_client *client, const char *request_id_json,
                           const char *result_json, oms_error *error);
int32_t oms_client_respond_error(oms_client *client,
                                 const char *request_id_json, int32_t code,
                                 const char *message, const char *data_json,
                                 oms_error *error);
int32_t oms_client_saved_route(oms_client *client, int32_t has_timeout,
                               double timeout_seconds, int32_t *out_has_route,
                               char **out_route_json, oms_error *error);
void oms_client_set_request_timeout(oms_client *client, int32_t has_value,
                                    double timeout_seconds);
int32_t oms_client_is_running(const oms_client *client);
long oms_client_process_id(const oms_client *client);
size_t oms_client_pending_request_count(const oms_client *client);
size_t oms_client_active_subscription_count(const oms_client *client);
size_t oms_client_pending_notification_count(const oms_client *client);

/* ------------------------------------------------------------------ */
/* Orchestration harness and sessions                                  */
/* ------------------------------------------------------------------ */

/* config JSON uses the same keys as oms_client_create plus provider/model/... */
int32_t oms_harness_create(const char *config_json,
                           const oms_callbacks *callbacks,
                           oms_harness **out_harness, oms_error *error);
void oms_harness_destroy(oms_harness *harness);
int32_t oms_harness_start(oms_harness *harness, oms_error *error);
void oms_harness_close(oms_harness *harness);
int32_t oms_harness_client(oms_harness *harness, oms_client **out_client,
                           oms_error *error);
int32_t oms_harness_start_session(oms_harness *harness,
                                  const char *session_id,
                                  oms_session **out_session, oms_error *error);
/* options JSON: permission_mode */
int32_t oms_harness_resume_session(oms_harness *harness,
                                   const char *session_id,
                                   const char *options_json,
                                   oms_session **out_session, oms_error *error);
/* request JSON: content_blocks, session_id, time_zone */
int32_t oms_harness_run(oms_harness *harness, const char *request_json,
                        const oms_observer *observer, char **out_run_json,
                        oms_error *error);
void oms_session_destroy(oms_session *session);
const char *oms_session_id(const oms_session *session);
int32_t oms_session_get_working_directory(oms_session *session,
                                           char **out_cwd_json,
                                           oms_error *error);
int32_t oms_session_set_working_directory(oms_session *session,
                                           const char *path,
                                           char **out_cwd_json,
                                           oms_error *error);
/* request JSON: content_blocks, time_zone */
int32_t oms_session_run(oms_session *session, const char *request_json,
                        const oms_observer *observer, char **out_run_json,
                        oms_error *error);

#ifdef __cplusplus
}
#endif

#endif /* OH_MY_AGENT_SDK_C_API_H */
