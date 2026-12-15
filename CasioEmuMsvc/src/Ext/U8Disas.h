#pragma once

#include <iostream>
#include <string>
#include <map>
void decode(std::ostream& out,uint8_t*& buf,uint32_t pc,std::map<int,bool>& labels);