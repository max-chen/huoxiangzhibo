#include "app.h"
#include "signature.h"
#include "esp_random.h"
#include "psa/crypto.h"
#include <atomic>
namespace {
bool md5(const uint8_t *data, size_t size, uint8_t *out) {
  size_t n = 0;
  return psa_hash_compute(PSA_ALG_MD5, data, size, out, 16, &n) == PSA_SUCCESS && n == 16;
}
std::atomic<uint8_t> sequence{0};
} // namespace
bool signer_available() {
  // Only advertise an implemented signer after the board's actual hash backend
  // passes a deterministic vector. This does NOT attest platform acceptance.
  static const bool passed = psa_crypto_init() == PSA_SUCCESS && live::signature_self_test(md5);
  return passed;
}
void start_signer_status() {
  set_state("sign_failed", "板上原生实验签名计算失败或自检未通过；未握手，不使用电脑或云签名。");
}
esp_err_t sign_on_device(const std::string &room, const std::string &visitor, std::string &signature) {
  signature.clear();
  if (live::signature_input(room, visitor).empty()) return ESP_ERR_INVALID_ARG;
  if (!signer_available()) return ESP_ERR_NOT_SUPPORTED;
  const live::SignatureEntropy entropy{esp_random(), esp_random(), esp_random()};
  return live::douyin_signature(room, visitor, uint8_t(sequence.fetch_add(1) + 1), entropy, md5, signature)
             ? ESP_OK : ESP_FAIL;
}
