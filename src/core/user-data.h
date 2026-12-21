#pragma once
#include <string>
#include <vector>
namespace aia {
bool protect_user_data(const std::string &, std::vector<unsigned char> &);
bool unprotect_user_data(const std::vector<unsigned char> &, std::string &);
} // namespace aia
