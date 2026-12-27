#ifndef STARVEJIT_DBGHELP_PROXY_H
#define STARVEJIT_DBGHELP_PROXY_H

#include <stdint.h>

#define SJ_DBGHELP_NUM_EXPORTS 200

/* Authoritative Win64 DbgHelp / Imagehlp / WdbgExts / Wine export table:
**   X(index, symbol_name, win64_param_count)
**
** Every parameter and return value across all 200 exports is a Win64 integer,
** enum, handle, or pointer scalar (0 floating-point or by-value >8B struct
** parameters). Matching each export's exact parameter count (0..10) ensures
** compiler-generated tail-call forwarders never read past a caller's 32-byte
** shadow space while forwarding all stack parameters (5..10) intact.
*/
#define SJ_DBGHELP_EXPORTS(X) \
  X(  0, DbgHelpCreateUserDump, 3) \
  X(  1, DbgHelpCreateUserDumpW, 3) \
  X(  2, EnumDirTree, 6) \
  X(  3, EnumDirTreeW, 6) \
  X(  4, EnumerateLoadedModules, 3) \
  X(  5, EnumerateLoadedModules64, 3) \
  X(  6, EnumerateLoadedModulesEx, 3) \
  X(  7, EnumerateLoadedModulesExW, 3) \
  X(  8, EnumerateLoadedModulesW64, 3) \
  X(  9, ExtensionApiVersion, 0) \
  X( 10, FindDebugInfoFile, 3) \
  X( 11, FindDebugInfoFileEx, 5) \
  X( 12, FindDebugInfoFileExW, 5) \
  X( 13, FindExecutableImage, 3) \
  X( 14, FindExecutableImageEx, 5) \
  X( 15, FindExecutableImageExW, 5) \
  X( 16, FindFileInPath, 8) \
  X( 17, FindFileInSearchPath, 7) \
  X( 18, GetTimestampForLoadedLibrary, 1) \
  X( 19, ImageDirectoryEntryToData, 4) \
  X( 20, ImageDirectoryEntryToDataEx, 5) \
  X( 21, ImageNtHeader, 1) \
  X( 22, ImageRvaToSection, 3) \
  X( 23, ImageRvaToVa, 4) \
  X( 24, ImagehlpApiVersion, 0) \
  X( 25, ImagehlpApiVersionEx, 1) \
  X( 26, MakeSureDirectoryPathExists, 1) \
  X( 27, MiniDumpReadDumpStream, 5) \
  X( 28, MiniDumpWriteDump, 7) \
  X( 29, SearchTreeForFile, 3) \
  X( 30, SearchTreeForFileW, 3) \
  X( 31, StackWalk, 9) \
  X( 32, StackWalk64, 9) \
  X( 33, StackWalkEx, 10) \
  X( 34, SymAddSourceStream, 5) \
  X( 35, SymAddSourceStreamA, 5) \
  X( 36, SymAddSourceStreamW, 5) \
  X( 37, SymAddSymbol, 6) \
  X( 38, SymAddSymbolW, 6) \
  X( 39, SymAddrIncludeInlineTrace, 2) \
  X( 40, SymCleanup, 1) \
  X( 41, SymCompareInlineTrace, 6) \
  X( 42, SymDeleteSymbol, 5) \
  X( 43, SymDeleteSymbolW, 5) \
  X( 44, SymEnumLines, 6) \
  X( 45, SymEnumLinesW, 6) \
  X( 46, SymEnumProcesses, 2) \
  X( 47, SymEnumSourceFileTokens, 3) \
  X( 48, SymEnumSourceFiles, 5) \
  X( 49, SymEnumSourceFilesW, 5) \
  X( 50, SymEnumSourceLines, 8) \
  X( 51, SymEnumSourceLinesW, 8) \
  X( 52, SymEnumSym, 4) \
  X( 53, SymEnumSymbols, 5) \
  X( 54, SymEnumSymbolsForAddr, 4) \
  X( 55, SymEnumSymbolsForAddrW, 4) \
  X( 56, SymEnumSymbolsW, 5) \
  X( 57, SymEnumTypes, 4) \
  X( 58, SymEnumTypesByName, 5) \
  X( 59, SymEnumTypesByNameW, 5) \
  X( 60, SymEnumTypesW, 4) \
  X( 61, SymEnumerateModules, 3) \
  X( 62, SymEnumerateModules64, 3) \
  X( 63, SymEnumerateModulesW64, 3) \
  X( 64, SymEnumerateSymbols, 4) \
  X( 65, SymEnumerateSymbols64, 4) \
  X( 66, SymEnumerateSymbolsW, 4) \
  X( 67, SymEnumerateSymbolsW64, 4) \
  X( 68, SymFindDebugInfoFile, 5) \
  X( 69, SymFindDebugInfoFileW, 5) \
  X( 70, SymFindExecutableImage, 5) \
  X( 71, SymFindExecutableImageW, 5) \
  X( 72, SymFindFileInPath, 10) \
  X( 73, SymFindFileInPathW, 10) \
  X( 74, SymFromAddr, 4) \
  X( 75, SymFromAddrW, 4) \
  X( 76, SymFromIndex, 4) \
  X( 77, SymFromIndexW, 4) \
  X( 78, SymFromInlineContext, 5) \
  X( 79, SymFromInlineContextW, 5) \
  X( 80, SymFromName, 3) \
  X( 81, SymFromNameW, 3) \
  X( 82, SymFromToken, 4) \
  X( 83, SymFromTokenW, 4) \
  X( 84, SymFunctionTableAccess, 2) \
  X( 85, SymFunctionTableAccess64, 2) \
  X( 86, SymGetExtendedOption, 1) \
  X( 87, SymGetFileLineOffsets64, 5) \
  X( 88, SymGetHomeDirectory, 3) \
  X( 89, SymGetHomeDirectoryW, 3) \
  X( 90, SymGetLineFromAddr, 4) \
  X( 91, SymGetLineFromAddr64, 4) \
  X( 92, SymGetLineFromAddrW, 4) \
  X( 93, SymGetLineFromAddrW64, 4) \
  X( 94, SymGetLineFromInlineContext, 6) \
  X( 95, SymGetLineFromInlineContextW, 6) \
  X( 96, SymGetLineFromName, 6) \
  X( 97, SymGetLineFromName64, 6) \
  X( 98, SymGetLineFromNameW64, 6) \
  X( 99, SymGetLineNext, 2) \
  X(100, SymGetLineNext64, 2) \
  X(101, SymGetLineNextW64, 2) \
  X(102, SymGetLinePrev, 2) \
  X(103, SymGetLinePrev64, 2) \
  X(104, SymGetLinePrevW64, 2) \
  X(105, SymGetModuleBase, 2) \
  X(106, SymGetModuleBase64, 2) \
  X(107, SymGetModuleInfo, 3) \
  X(108, SymGetModuleInfo64, 3) \
  X(109, SymGetModuleInfoW, 3) \
  X(110, SymGetModuleInfoW64, 3) \
  X(111, SymGetOmapBlockBase, 2) \
  X(112, SymGetOptions, 0) \
  X(113, SymGetScope, 4) \
  X(114, SymGetScopeW, 4) \
  X(115, SymGetSearchPath, 3) \
  X(116, SymGetSearchPathW, 3) \
  X(117, SymGetSourceFile, 6) \
  X(118, SymGetSourceFileFromToken, 5) \
  X(119, SymGetSourceFileFromTokenW, 5) \
  X(120, SymGetSourceFileToken, 5) \
  X(121, SymGetSourceFileTokenW, 5) \
  X(122, SymGetSourceFileW, 6) \
  X(123, SymGetSourceVarFromToken, 6) \
  X(124, SymGetSourceVarFromTokenW, 6) \
  X(125, SymGetSymFromAddr, 4) \
  X(126, SymGetSymFromAddr64, 4) \
  X(127, SymGetSymFromName, 3) \
  X(128, SymGetSymFromName64, 3) \
  X(129, SymGetSymNext, 2) \
  X(130, SymGetSymNext64, 2) \
  X(131, SymGetSymPrev, 2) \
  X(132, SymGetSymPrev64, 2) \
  X(133, SymGetSymbolFile, 8) \
  X(134, SymGetSymbolFileW, 8) \
  X(135, SymGetTypeFromName, 4) \
  X(136, SymGetTypeFromNameW, 4) \
  X(137, SymGetTypeInfo, 5) \
  X(138, SymGetTypeInfoEx, 3) \
  X(139, SymGetUnwindInfo, 4) \
  X(140, SymInitialize, 3) \
  X(141, SymInitializeW, 3) \
  X(142, SymLoadModule, 6) \
  X(143, SymLoadModule64, 6) \
  X(144, SymLoadModuleEx, 8) \
  X(145, SymLoadModuleExW, 8) \
  X(146, SymMatchFileName, 4) \
  X(147, SymMatchFileNameW, 4) \
  X(148, SymMatchString, 3) \
  X(149, SymMatchStringA, 3) \
  X(150, SymMatchStringW, 3) \
  X(151, SymNext, 2) \
  X(152, SymNextW, 2) \
  X(153, SymPrev, 2) \
  X(154, SymPrevW, 2) \
  X(155, SymQueryInlineTrace, 7) \
  X(156, SymRefreshModuleList, 1) \
  X(157, SymRegisterCallback, 3) \
  X(158, SymRegisterCallback64, 3) \
  X(159, SymRegisterCallbackW64, 3) \
  X(160, SymRegisterFunctionEntryCallback, 3) \
  X(161, SymRegisterFunctionEntryCallback64, 3) \
  X(162, SymSearch, 9) \
  X(163, SymSearchW, 9) \
  X(164, SymSetContext, 3) \
  X(165, SymSetExtendedOption, 2) \
  X(166, SymSetHomeDirectory, 2) \
  X(167, SymSetHomeDirectoryW, 2) \
  X(168, SymSetOptions, 1) \
  X(169, SymSetParentWindow, 1) \
  X(170, SymSetScopeFromAddr, 2) \
  X(171, SymSetScopeFromIndex, 3) \
  X(172, SymSetScopeFromInlineContext, 3) \
  X(173, SymSetSearchPath, 2) \
  X(174, SymSetSearchPathW, 2) \
  X(175, SymSetSymWithAddr64, 3) \
  X(176, SymSrvDeltaName, 5) \
  X(177, SymSrvDeltaNameW, 5) \
  X(178, SymSrvGetFileIndexInfo, 3) \
  X(179, SymSrvGetFileIndexInfoW, 3) \
  X(180, SymSrvGetFileIndexString, 6) \
  X(181, SymSrvGetFileIndexStringW, 6) \
  X(182, SymSrvGetFileIndexes, 5) \
  X(183, SymSrvGetFileIndexesW, 5) \
  X(184, SymSrvGetSupplement, 4) \
  X(185, SymSrvGetSupplementW, 4) \
  X(186, SymSrvIsStore, 2) \
  X(187, SymSrvIsStoreW, 2) \
  X(188, SymSrvStoreFile, 4) \
  X(189, SymSrvStoreFileW, 4) \
  X(190, SymSrvStoreSupplement, 5) \
  X(191, SymSrvStoreSupplementW, 5) \
  X(192, SymUnDName, 3) \
  X(193, SymUnDName64, 3) \
  X(194, SymUnloadModule, 2) \
  X(195, SymUnloadModule64, 2) \
  X(196, UnDecorateSymbolName, 4) \
  X(197, UnDecorateSymbolNameW, 4) \
  X(198, WinDbgExtensionDllInit, 3) \
  X(199, wine_get_module_information, 4)

extern void *g_dbghelp_procs[SJ_DBGHELP_NUM_EXPORTS];
void *sj_resolve_dbghelp(uint32_t idx);

#ifndef SJ_DBGHELP_PROXY_NO_NAMES
#define SJ_DBGHELP_NAME_ROW(idx, name, arity) #name,
static const char *const g_dbghelp_names[SJ_DBGHELP_NUM_EXPORTS] = {
  SJ_DBGHELP_EXPORTS(SJ_DBGHELP_NAME_ROW)
};
#undef SJ_DBGHELP_NAME_ROW
#endif

#endif
