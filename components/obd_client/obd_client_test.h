#ifndef OBD_CLIENT_TEST_H
#define OBD_CLIENT_TEST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool obd_client_test_process_response(uint8_t requested_pid,
                                      const uint8_t *payload, size_t length);
bool obd_client_test_expire_request(uint8_t requested_pid, int64_t elapsed_us);
bool obd_client_test_adaptive_timeout_late_response_and_gap(void);
bool obd_client_test_uds_pending_timing(void);
bool obd_client_test_scheduler_arbiter(void);
bool obd_client_test_deferred_logs(void);
bool obd_client_test_stage_timing(void);
bool obd_client_test_header_refresh(void);
bool obd_client_test_discovery_interleaving(void);
bool obd_client_test_pid_focus_due_persists(void);
bool obd_client_test_transient_failure_policy(void);
bool obd_client_test_did_discovery_order(void);
bool obd_client_test_did_discovery_timeout_skips_candidate(void);
bool obd_client_test_transmission_discovery(void);
bool obd_client_test_did_response(uint16_t did, const uint8_t *data,
                                  size_t length, double *value);
bool obd_client_test_did_tx_failure(void);
bool obd_client_test_did_focus_change_due(void);
bool obd_client_test_pid_focus_eligibility(void);
bool obd_client_test_vehicle_identity_fallback(void);
bool obd_client_test_vehicle_info_responses(void);
bool obd_client_test_manual_ownership(void);
bool obd_client_test_did_scan_candidates(void);
bool obd_client_test_did_scan_pending(void);
bool obd_client_test_mode09_pdu(void);

#endif
