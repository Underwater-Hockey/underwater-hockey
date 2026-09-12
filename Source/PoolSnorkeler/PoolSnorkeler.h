#pragma once

#include "CoreMinimal.h"
#include "Logging/LogMacros.h"

/** Shared gameplay log category for the whole module (defined in PoolSnorkeler.cpp).
    It lives here rather than as a DEFINE_LOG_CATEGORY_STATIC per file because UBT
    unity-builds the module's .cpp files together, and two statics of the same name
    in one translation unit is a redefinition error. */
DECLARE_LOG_CATEGORY_EXTERN(LogSnorkeler, Log, All);
