#include "secret.h"

#include <windows.h>

#include <dpapi.h>

#include <stdexcept>

namespace secret {
    namespace {
        DATA_BLOB blob(std::string_view data) {
            return {DWORD(data.size()), reinterpret_cast<BYTE *>(const_cast<char *>(data.data()))};
        }

        std::string take(DATA_BLOB &out) {
            std::string result(reinterpret_cast<char *>(out.pbData), out.cbData);
            SecureZeroMemory(out.pbData, out.cbData);
            LocalFree(out.pbData);
            return result;
        }
    }

    std::string protect(std::string_view plain) {
        DATA_BLOB in = blob(plain), out{};
        if (!CryptProtectData(&in, L"RE:WTF", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
            throw std::runtime_error("Windows could not encrypt the password");
        }
        return take(out);
    }

    std::string reveal(std::string_view stored) {
        DATA_BLOB in = blob(stored), out{};
        if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) {
            throw std::runtime_error("Windows could not decrypt the password");
        }
        return take(out);
    }
}
