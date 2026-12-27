#ifndef MYOS_IOMMU_H
#define MYOS_IOMMU_H

#include "../include/types.h"

void iommu_init(void);
int  iommu_is_active(void);

#endif
