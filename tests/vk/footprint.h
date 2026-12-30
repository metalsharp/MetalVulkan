/* The process's memory as macOS counts it (Activity Monitor's "Memory"), in MB. */
#pragma once
#include <mach/mach.h>

static double footprint_mb(void)
{
    task_vm_info_data_t info;
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &count)) return 0;
    return info.phys_footprint / 1048576.0;
}
