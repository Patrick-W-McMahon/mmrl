#include "mmrl/mmrl.h"
int main() { return mmrl_abi_version() == MMRL_ABI_VERSION ? 0 : 1; }
