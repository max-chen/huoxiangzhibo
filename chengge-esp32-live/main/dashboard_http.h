#pragma once
#include "esp_http_server.h"

// The MIME declaration must survive error responses too. SDK send_err resets
// Content-Type to text/html without a charset, so use sendstr for our errors.
static inline void secure_headers(httpd_req_t *r) {
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
  httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
  httpd_resp_set_hdr(r, "Referrer-Policy", "no-referrer");
  httpd_resp_set_hdr(
      r, "Content-Security-Policy",
      "default-src 'self'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src "
      "'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'");
}
static inline esp_err_t utf8_error(httpd_req_t *r, const char *status, const char *message) {
  secure_headers(r);
  httpd_resp_set_status(r, status);
  httpd_resp_set_type(r, "text/plain; charset=utf-8");
  return httpd_resp_sendstr(r, message);
}
static inline esp_err_t utf8_page(httpd_req_t *r, const char *body, size_t size) {
  secure_headers(r);
  httpd_resp_set_type(r, "text/html; charset=utf-8");
  return httpd_resp_send(r, body, size);
}
