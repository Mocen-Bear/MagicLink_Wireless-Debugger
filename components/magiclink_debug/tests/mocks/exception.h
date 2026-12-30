#pragma once
typedef struct exception { int unused; } exception_s;
#define TRY(x) if (1)
#define CATCH() else switch (0)
#define EXCEPTION_ALL 0
