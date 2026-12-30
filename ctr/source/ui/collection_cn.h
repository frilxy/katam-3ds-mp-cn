#pragma once
#include "../app_wide.h"

// Call once on the newly rendered picture before upload. -1: elsewhere, -2: locked.
void collection_cn_draw(const AppPicture *p, int field);
