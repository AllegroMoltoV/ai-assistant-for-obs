#include "user-data.h"
#ifdef _WIN32
#include <windows.h>
#include <dpapi.h>
#endif
namespace aia {
#ifdef _WIN32
bool protect_user_data(const std::string &plain, std::vector<unsigned char> &out)
{
	DATA_BLOB in;
	in.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(plain.data()));
	in.cbData = static_cast<DWORD>(plain.size());
	DATA_BLOB blob = {};
	if (!CryptProtectData(&in, L"ai-assistant-for-obs", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
			      &blob))
		return false;
	out.assign(blob.pbData, blob.pbData + blob.cbData);
	LocalFree(blob.pbData);
	return true;
}

bool unprotect_user_data(const std::vector<unsigned char> &cipher, std::string &out)
{
	DATA_BLOB in;
	in.pbData = const_cast<BYTE *>(cipher.data());
	in.cbData = static_cast<DWORD>(cipher.size());
	DATA_BLOB blob = {};
	if (cipher.empty() ||
	    !CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &blob))
		return false;
	out.assign(reinterpret_cast<const char *>(blob.pbData), blob.cbData);
	LocalFree(blob.pbData);
	return true;
}

#else
bool protect_user_data(const std::string &, std::vector<unsigned char> &)
{
	return false;
}
bool unprotect_user_data(const std::vector<unsigned char> &, std::string &)
{
	return false;
}
#endif
} // namespace aia
