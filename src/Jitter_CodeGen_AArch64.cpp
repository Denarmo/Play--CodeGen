#include <algorithm>
#include <stdexcept>
#include "Jitter_CodeGen_AArch64.h"
#include "BitManip.h"

using namespace Jitter;

// clang-format off
CAArch64Assembler::REGISTER32 CCodeGen_AArch64::g_registers[MAX_REGISTERS] =
{
	//Callee-saved registers (0..7)
	CAArch64Assembler::w20,
	CAArch64Assembler::w21,
	CAArch64Assembler::w22,
	CAArch64Assembler::w23,
	CAArch64Assembler::w24,
	CAArch64Assembler::w25,
	CAArch64Assembler::w26,
	CAArch64Assembler::w27,
	//Caller-saved scratch registers (8..15), allocated only in non-OP_CALL ranges
	CAArch64Assembler::w3,
	CAArch64Assembler::w4,
	CAArch64Assembler::w5,
	CAArch64Assembler::w6,
	CAArch64Assembler::w7,
	CAArch64Assembler::w0,
	CAArch64Assembler::w1,
	CAArch64Assembler::w2,
};

CAArch64Assembler::REGISTERMD CCodeGen_AArch64::g_registersMd[MAX_MDREGISTERS] =
{
	//v0-v3 are used for work values, v7-v15 need to be preserved
	CAArch64Assembler::v4,  CAArch64Assembler::v5,  CAArch64Assembler::v6,  CAArch64Assembler::v7,
	CAArch64Assembler::v16, CAArch64Assembler::v17, CAArch64Assembler::v18, CAArch64Assembler::v19,
	CAArch64Assembler::v20, CAArch64Assembler::v21, CAArch64Assembler::v22, CAArch64Assembler::v23,
	CAArch64Assembler::v24, CAArch64Assembler::v25, CAArch64Assembler::v26, CAArch64Assembler::v27,
	CAArch64Assembler::v28, CAArch64Assembler::v29, CAArch64Assembler::v30, CAArch64Assembler::v31,
};

CAArch64Assembler::REGISTER32 CCodeGen_AArch64::g_tempRegisters[MAX_TEMP_REGS] =
{
	CAArch64Assembler::w9,
	CAArch64Assembler::w10,
	CAArch64Assembler::w11,
	CAArch64Assembler::w12,
	CAArch64Assembler::w13,
	CAArch64Assembler::w14,
	CAArch64Assembler::w15
};

CAArch64Assembler::REGISTER64 CCodeGen_AArch64::g_tempRegisters64[MAX_TEMP_REGS] =
{
	CAArch64Assembler::x9,
	CAArch64Assembler::x10,
	CAArch64Assembler::x11,
	CAArch64Assembler::x12,
	CAArch64Assembler::x13,
	CAArch64Assembler::x14,
	CAArch64Assembler::x15
};

CAArch64Assembler::REGISTERMD CCodeGen_AArch64::g_tempRegistersMd[MAX_TEMP_MD_REGS] =
{
	CAArch64Assembler::v0,
	CAArch64Assembler::v1,
	CAArch64Assembler::v2,
	CAArch64Assembler::v3,
};

CAArch64Assembler::REGISTER32 CCodeGen_AArch64::g_paramRegisters[MAX_PARAM_REGS] =
{
	CAArch64Assembler::w0,
	CAArch64Assembler::w1,
	CAArch64Assembler::w2,
	CAArch64Assembler::w3,
	CAArch64Assembler::w4,
	CAArch64Assembler::w5,
	CAArch64Assembler::w6,
	CAArch64Assembler::w7,
};

CAArch64Assembler::REGISTER64 CCodeGen_AArch64::g_paramRegisters64[MAX_PARAM_REGS] =
{
	CAArch64Assembler::x0,
	CAArch64Assembler::x1,
	CAArch64Assembler::x2,
	CAArch64Assembler::x3,
	CAArch64Assembler::x4,
	CAArch64Assembler::x5,
	CAArch64Assembler::x6,
	CAArch64Assembler::x7,
};
// clang-format on

CAArch64Assembler::REGISTER64 CCodeGen_AArch64::g_baseRegister = CAArch64Assembler::x19;

const LITERAL128 CCodeGen_AArch64::g_fpClampMask1(0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF, 0x7F7FFFFF);
const LITERAL128 CCodeGen_AArch64::g_fpClampMask2(0xFF7FFFFF, 0xFF7FFFFF, 0xFF7FFFFF, 0xFF7FFFFF);

static bool isMask(uint32 value)
{
	return value && (((value + 1) & value) == 0);
}

static bool isShiftedMask(uint32 value)
{
	return value && isMask((value - 1) | value);
}

static CAArch64Assembler::CONDITION GetConditionCode(Jitter::CONDITION cond)
{
	switch(cond)
	{
	case CONDITION_EQ:
		return CAArch64Assembler::CONDITION_EQ;
	case CONDITION_NE:
		return CAArch64Assembler::CONDITION_NE;
	case CONDITION_BL:
		return CAArch64Assembler::CONDITION_CC;
	case CONDITION_BE:
		return CAArch64Assembler::CONDITION_LS;
	case CONDITION_AB:
		return CAArch64Assembler::CONDITION_HI;
	case CONDITION_AE:
		return CAArch64Assembler::CONDITION_CS;
	case CONDITION_LT:
		return CAArch64Assembler::CONDITION_LT;
	case CONDITION_LE:
		return CAArch64Assembler::CONDITION_LE;
	case CONDITION_GT:
		return CAArch64Assembler::CONDITION_GT;
	case CONDITION_GE:
		return CAArch64Assembler::CONDITION_GE;
	default:
		assert(false);
		return CAArch64Assembler::CONDITION_AL;
	}
}

template <typename AddSubOp>
void CCodeGen_AArch64::Emit_AddSub_VarAnyVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	((m_assembler).*(AddSubOp::OpReg()))(dstReg, src1Reg, src2Reg);
	CommitSymbolRegister(dst, dstReg);
}

template <typename AddSubOp>
void CCodeGen_AArch64::Emit_AddSub_VarVarCst(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	assert(src2->m_type == SYM_CONSTANT);

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());

	ADDSUB_IMM_PARAMS addSubImmParams;
	if(TryGetAddSubImmParams(src2->m_valueLow, addSubImmParams))
	{
		((m_assembler).*(AddSubOp::OpImm()))(dstReg, src1Reg, addSubImmParams.imm, addSubImmParams.shiftType);
	}
	else if(TryGetAddSubImmParams(-static_cast<int32>(src2->m_valueLow), addSubImmParams))
	{
		((m_assembler).*(AddSubOp::OpImmRev()))(dstReg, src1Reg, addSubImmParams.imm, addSubImmParams.shiftType);
	}
	else
	{
		auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		((m_assembler).*(AddSubOp::OpReg()))(dstReg, src1Reg, src2Reg);
	}

	CommitSymbolRegister(dst, dstReg);
}

template <typename ShiftOp>
void CCodeGen_AArch64::Emit_Shift_VarAnyVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	((m_assembler).*(ShiftOp::OpReg()))(dstReg, src1Reg, src2Reg);
	CommitSymbolRegister(dst, dstReg);
}

template <typename ShiftOp>
void CCodeGen_AArch64::Emit_Shift_VarVarCst(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	assert(src2->m_type == SYM_CONSTANT);

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	((m_assembler).*(ShiftOp::OpImm()))(dstReg, src1Reg, src2->m_valueLow);
	CommitSymbolRegister(dst, dstReg);
}

template <typename LogicOp>
void CCodeGen_AArch64::Emit_Logic_VarAnyVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	((m_assembler).*(LogicOp::OpReg()))(dstReg, src1Reg, src2Reg);
	CommitSymbolRegister(dst, dstReg);
}

template <typename LogicOp>
void CCodeGen_AArch64::Emit_Logic_VarVarCst(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	assert(src2->m_type == SYM_CONSTANT);
	assert(src2->m_valueLow != 0);

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());

	LOGICAL_IMM_PARAMS logicalImmParams;
	if(TryGetLogicalImmParams(src2->m_valueLow, logicalImmParams))
	{
		((m_assembler).*(LogicOp::OpImm()))(dstReg, src1Reg,
		                                    logicalImmParams.n, logicalImmParams.immr, logicalImmParams.imms);
	}
	else
	{
		auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		((m_assembler).*(LogicOp::OpReg()))(dstReg, src1Reg, src2Reg);
	}
	CommitSymbolRegister(dst, dstReg);
}

template <bool isSigned>
void CCodeGen_AArch64::Emit_Mul_Tmp64AnyAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	assert(dst->m_type == SYM_TEMPORARY64);

	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	auto dstReg = GetNextTempRegister64();

	if(isSigned)
	{
		m_assembler.Smull(dstReg, src1Reg, src2Reg);
	}
	else
	{
		m_assembler.Umull(dstReg, src1Reg, src2Reg);
	}

	m_assembler.Str(dstReg, CAArch64Assembler::xSP, dst->m_stackLocation);
}

template <bool isSigned>
void CCodeGen_AArch64::Emit_Div_Tmp64AnyAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	assert(dst->m_type == SYM_TEMPORARY64);

	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	auto resReg = GetNextTempRegister();
	auto modReg = GetNextTempRegister();

	if(isSigned)
	{
		m_assembler.Sdiv(resReg, src1Reg, src2Reg);
	}
	else
	{
		m_assembler.Udiv(resReg, src1Reg, src2Reg);
	}

	m_assembler.Msub(modReg, resReg, src2Reg, src1Reg);

	m_assembler.Str(resReg, CAArch64Assembler::xSP, dst->m_stackLocation + 0);
	m_assembler.Str(modReg, CAArch64Assembler::xSP, dst->m_stackLocation + 4);
}

// clang-format off
#define LOGIC_CONST_MATCHERS(LOGICOP_CST, LOGICOP) \
	{ LOGICOP_CST,          MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_CONSTANT,    MATCH_NIL, &CCodeGen_AArch64::Emit_Logic_VarVarCst<LOGICOP>        }, \
	{ LOGICOP_CST,          MATCH_VARIABLE,       MATCH_ANY,            MATCH_VARIABLE,    MATCH_NIL, &CCodeGen_AArch64::Emit_Logic_VarAnyVar<LOGICOP>        },

CCodeGen_AArch64::CONSTMATCHER CCodeGen_AArch64::g_constMatchers[] =
{
	{ OP_NOP,            MATCH_NIL,            MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Nop                                 },

	{ OP_MOV,            MATCH_REGISTER,       MATCH_REGISTER,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mov_RegReg                          },
	{ OP_MOV,            MATCH_REGISTER,       MATCH_MEMORY,         MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mov_RegMem                          },
	{ OP_MOV,            MATCH_REGISTER,       MATCH_CONSTANT,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mov_RegCst                          },
	{ OP_MOV,            MATCH_MEMORY,         MATCH_REGISTER,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mov_MemReg                          },
	{ OP_MOV,            MATCH_MEMORY,         MATCH_MEMORY,         MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mov_MemMem                          },
	{ OP_MOV,            MATCH_MEMORY,         MATCH_CONSTANT,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mov_MemCst                          },

	{ OP_MOV,            MATCH_REG_REF,        MATCH_MEM_REF,        MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mov_RegRefMemRef                    },
	{ OP_MOV,            MATCH_MEM_REF,        MATCH_REG_REF,        MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mov_MemRefRegRef                    },

	{ OP_NOT,            MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Not_VarVar                          },
	{ OP_LZC,            MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Lzc_VarVar                          },
	
	{ OP_RELTOREF,       MATCH_VAR_REF,        MATCH_CONSTANT,       MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_RelToRef_VarCst                     },

	{ OP_ADDREF,         MATCH_VAR_REF,        MATCH_VAR_REF,        MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_AddRef_VarVarAny                    },

	{ OP_ISREFNULL,      MATCH_VARIABLE,       MATCH_VAR_REF,        MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_IsRefNull_VarVar                    },

	{ OP_LOADFROMREF,    MATCH_VARIABLE,       MATCH_VAR_REF,        MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_LoadFromRef_VarVar                  },

	{ OP_LOADFROMPAGE,   MATCH_VARIABLE,       MATCH_ANY32,          MATCH_NIL,           MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess                          },
	{ OP_LOAD8FROMPAGE,  MATCH_VARIABLE,       MATCH_ANY32,          MATCH_NIL,           MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess                          },
	{ OP_LOAD16FROMPAGE, MATCH_VARIABLE,       MATCH_ANY32,          MATCH_NIL,           MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess                          },
	{ OP_LOAD64FROMPAGE, MATCH_MEMORY64,       MATCH_ANY32,          MATCH_NIL,           MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess64                        },
	{ OP_MD_LOADFROMPAGE,MATCH_VARIABLE128,    MATCH_ANY32,          MATCH_NIL,           MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess128                       },
	{ OP_FP_LOADFROMPAGE,MATCH_FP_VARIABLE32,  MATCH_ANY32,          MATCH_NIL,           MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccessFp32                      },
	{ OP_STOREATPAGE,    MATCH_NIL,            MATCH_ANY32,          MATCH_ANY32,         MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess                          },
	{ OP_STORE8ATPAGE,   MATCH_NIL,            MATCH_ANY32,          MATCH_ANY32,         MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess                          },
	{ OP_STORE16ATPAGE,  MATCH_NIL,            MATCH_ANY32,          MATCH_ANY32,         MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess                          },
	{ OP_STORE64ATPAGE,  MATCH_NIL,            MATCH_ANY32,          MATCH_MEMORY64,      MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess64                        },
	{ OP_STORE64ATPAGE,  MATCH_NIL,            MATCH_ANY32,          MATCH_CONSTANT64,    MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess64                        },
	{ OP_MD_STOREATPAGE, MATCH_NIL,            MATCH_ANY32,          MATCH_VARIABLE128,   MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccess128                       },
	{ OP_FP_STOREATPAGE, MATCH_NIL,            MATCH_ANY32,          MATCH_FP_VARIABLE32, MATCH_ANY,      &CCodeGen_AArch64::Emit_PageAccessFp32                      },
	{ OP_LOADFROMREF,    MATCH_VARIABLE,       MATCH_VAR_REF,        MATCH_ANY32,         MATCH_NIL,      &CCodeGen_AArch64::Emit_LoadFromRef_VarVarAny               },

	{ OP_LOADFROMREF,    MATCH_VAR_REF,        MATCH_VAR_REF,        MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_LoadFromRef_Ref_VarVar              },
	{ OP_LOADFROMREF,    MATCH_VAR_REF,        MATCH_VAR_REF,        MATCH_ANY32,         MATCH_NIL,      &CCodeGen_AArch64::Emit_LoadFromRef_Ref_VarVarAny           },

	{ OP_LOAD8FROMREF,   MATCH_VARIABLE,       MATCH_VAR_REF,        MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Load8FromRef_MemVar                 },
	{ OP_LOAD8FROMREF,   MATCH_VARIABLE,       MATCH_VAR_REF,        MATCH_ANY32,         MATCH_NIL,      &CCodeGen_AArch64::Emit_Load8FromRef_MemVarAny              },
	
	{ OP_LOAD16FROMREF,  MATCH_VARIABLE,       MATCH_VAR_REF,        MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Load16FromRef_MemVar                },
	{ OP_LOAD16FROMREF,  MATCH_VARIABLE,       MATCH_VAR_REF,        MATCH_ANY32,         MATCH_NIL,      &CCodeGen_AArch64::Emit_Load16FromRef_MemVarAny             },

	{ OP_STOREATREF,     MATCH_NIL,            MATCH_VAR_REF,        MATCH_ANY32,         MATCH_NIL,      &CCodeGen_AArch64::Emit_StoreAtRef_VarAny                   },
	{ OP_STOREATREF,     MATCH_NIL,            MATCH_VAR_REF,        MATCH_ANY32,         MATCH_ANY32,    &CCodeGen_AArch64::Emit_StoreAtRef_VarAnyAny                },

	{ OP_STORE8ATREF,    MATCH_NIL,            MATCH_VAR_REF,        MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Store8AtRef_VarAny                  },
	{ OP_STORE8ATREF,    MATCH_NIL,            MATCH_VAR_REF,        MATCH_ANY,           MATCH_ANY,      &CCodeGen_AArch64::Emit_Store8AtRef_VarAnyAny               },
	
	{ OP_STORE16ATREF,   MATCH_NIL,            MATCH_VAR_REF,        MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Store16AtRef_VarAny                 },
	{ OP_STORE16ATREF,   MATCH_NIL,            MATCH_VAR_REF,        MATCH_ANY,           MATCH_ANY,      &CCodeGen_AArch64::Emit_Store16AtRef_VarAnyAny              },

	{ OP_PARAM,          MATCH_NIL,            MATCH_CONTEXT,        MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Param_Ctx                           },
	{ OP_PARAM,          MATCH_NIL,            MATCH_REGISTER,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Param_Reg                           },
	{ OP_PARAM,          MATCH_NIL,            MATCH_MEMORY,         MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Param_Mem                           },
	{ OP_PARAM,          MATCH_NIL,            MATCH_CONSTANT,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Param_Cst                           },
	{ OP_PARAM,          MATCH_NIL,            MATCH_MEMORY64,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Param_Mem64                         },
	{ OP_PARAM,          MATCH_NIL,            MATCH_CONSTANT64,     MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Param_Cst64                         },
	{ OP_PARAM,          MATCH_NIL,            MATCH_REGISTER128,    MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Param_Reg128                        },
	{ OP_PARAM,          MATCH_NIL,            MATCH_MEMORY128,      MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Param_Mem128                        },
	
	{ OP_CALL,           MATCH_NIL,            MATCH_CONSTANTPTR,    MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Call                                },
	
	{ OP_RETVAL,         MATCH_REGISTER,       MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_RetVal_Reg                          },
	{ OP_RETVAL,         MATCH_TEMPORARY,      MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_RetVal_Tmp                          },
	{ OP_RETVAL,         MATCH_MEMORY64,       MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_RetVal_Mem64                        },
	{ OP_RETVAL,         MATCH_REGISTER128,    MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_RetVal_Reg128                       },
	{ OP_RETVAL,         MATCH_MEMORY128,      MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_RetVal_Mem128                       },
	
	{ OP_EXTERNJMP,      MATCH_NIL,            MATCH_CONSTANTPTR,    MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_ExternJmp                           },
	{ OP_EXTERNJMP_DYN,  MATCH_NIL,            MATCH_CONSTANTPTR,    MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_ExternJmpDynamic                    },
	{ OP_EXTERNJMP_REF,  MATCH_NIL,            MATCH_VAR_REF,        MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_ExternJmpRef                        },
	{ OP_EXTERNJMP_CALL, MATCH_NIL,            MATCH_ANY,            MATCH_CONSTANTPTR,   MATCH_CONSTANTPTR, &CCodeGen_AArch64::Emit_ExternJmpCall                    },
	{ OP_EXTERNJMP_CALL_REF, MATCH_NIL,        MATCH_VAR_REF,        MATCH_ANY,           MATCH_CONSTANTPTR, &CCodeGen_AArch64::Emit_ExternJmpCallRef                 },
	{ OP_EXTERNJMP_RAS_CHECK, MATCH_NIL,       MATCH_VARIABLE,       MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_ExternJmpRasCheck                   },

	{ OP_JMP,            MATCH_NIL,            MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Jmp                                 },
	
	{ OP_CONDJMP,        MATCH_NIL,            MATCH_ANY,            MATCH_VARIABLE,      MATCH_NIL,      &CCodeGen_AArch64::Emit_CondJmp_AnyVar                      },
	{ OP_CONDJMP,        MATCH_NIL,            MATCH_VARIABLE,       MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_CondJmp_VarCst                      },
	
	{ OP_CONDJMP,        MATCH_NIL,            MATCH_VAR_REF,        MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_CondJmp_Ref_VarCst                  },
	
	{ OP_CMP,            MATCH_VARIABLE,       MATCH_ANY,            MATCH_VARIABLE,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Cmp_VarAnyVar                       },
	{ OP_CMP,            MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Cmp_VarVarCst                       },
	
	{ OP_SELECT,         MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_ANY,           MATCH_ANY,      &CCodeGen_AArch64::Emit_Select_VarVarAnyAny                 },

	{ OP_CMPSELECT_P1,   MATCH_NIL,            MATCH_ANY,            MATCH_VARIABLE,      MATCH_NIL,      &CCodeGen_AArch64::Emit_CmpSelectP1_AnyVar                  },
	{ OP_CMPSELECT_P1,   MATCH_NIL,            MATCH_VARIABLE,       MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_CmpSelectP1_VarCst                  },
	{ OP_CMPSELECT_P2,   MATCH_VARIABLE,       MATCH_ANY,            MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_CmpSelectP2_VarAnyAny               },
	
	{ OP_SLL,            MATCH_VARIABLE,       MATCH_ANY,            MATCH_VARIABLE,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Shift_VarAnyVar<SHIFTOP_LSL>        },
	{ OP_SRL,            MATCH_VARIABLE,       MATCH_ANY,            MATCH_VARIABLE,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Shift_VarAnyVar<SHIFTOP_LSR>        },
	{ OP_SRA,            MATCH_VARIABLE,       MATCH_ANY,            MATCH_VARIABLE,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Shift_VarAnyVar<SHIFTOP_ASR>        },

	{ OP_SLL,            MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Shift_VarVarCst<SHIFTOP_LSL>        },
	{ OP_SRL,            MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Shift_VarVarCst<SHIFTOP_LSR>        },
	{ OP_SRA,            MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_Shift_VarVarCst<SHIFTOP_ASR>        },
	
	LOGIC_CONST_MATCHERS(OP_AND, LOGICOP_AND)
	LOGIC_CONST_MATCHERS(OP_OR,  LOGICOP_OR )
	LOGIC_CONST_MATCHERS(OP_XOR, LOGICOP_XOR)

	{ OP_ADD,            MATCH_VARIABLE,       MATCH_ANY,            MATCH_VARIABLE,      MATCH_NIL,      &CCodeGen_AArch64::Emit_AddSub_VarAnyVar<ADDSUBOP_ADD>      },
	{ OP_ADD,            MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_AddSub_VarVarCst<ADDSUBOP_ADD>      },
	{ OP_SUB,            MATCH_VARIABLE,       MATCH_ANY,            MATCH_VARIABLE,      MATCH_NIL,      &CCodeGen_AArch64::Emit_AddSub_VarAnyVar<ADDSUBOP_SUB>      },
	{ OP_SUB,            MATCH_VARIABLE,       MATCH_VARIABLE,       MATCH_CONSTANT,      MATCH_NIL,      &CCodeGen_AArch64::Emit_AddSub_VarVarCst<ADDSUBOP_SUB>      },
	
	{ OP_MUL,            MATCH_TEMPORARY64,    MATCH_ANY,            MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mul_Tmp64AnyAny<false>              },
	{ OP_MULS,           MATCH_TEMPORARY64,    MATCH_ANY,            MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Mul_Tmp64AnyAny<true>               },

	{ OP_DIV,            MATCH_TEMPORARY64,    MATCH_ANY,            MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Div_Tmp64AnyAny<false>              },
	{ OP_DIVS,           MATCH_TEMPORARY64,    MATCH_ANY,            MATCH_ANY,           MATCH_NIL,      &CCodeGen_AArch64::Emit_Div_Tmp64AnyAny<true>               },
	
	{ OP_LABEL,          MATCH_NIL,            MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      &CCodeGen_AArch64::MarkLabel                                },

	{ OP_MOV,            MATCH_NIL,            MATCH_NIL,            MATCH_NIL,           MATCH_NIL,      nullptr                                                     },
};
// clang-format on

CCodeGen_AArch64::CCodeGen_AArch64()
{
	const auto copyMatchers =
	    [this](const CONSTMATCHER* constMatchers) {
		    for(auto* constMatcher = constMatchers; constMatcher->emitter != nullptr; constMatcher++)
		    {
			    MATCHER matcher;
			    matcher.op = constMatcher->op;
			    matcher.dstType = constMatcher->dstType;
			    matcher.src1Type = constMatcher->src1Type;
			    matcher.src2Type = constMatcher->src2Type;
			    matcher.src3Type = constMatcher->src3Type;
			    matcher.emitter = std::bind(constMatcher->emitter, this, std::placeholders::_1);
			    m_matchers.insert(MatcherMapType::value_type(matcher.op, matcher));
		    }
	    };

	copyMatchers(g_constMatchers);
	copyMatchers(g_64ConstMatchers);
	copyMatchers(g_fpuConstMatchers);
	copyMatchers(g_mdConstMatchers);
}

void CCodeGen_AArch64::SetGenerateRelocatableCalls(bool generateRelocatableCalls)
{
	m_generateRelocatableCalls = generateRelocatableCalls;
}

unsigned int CCodeGen_AArch64::GetAvailableRegisterCount() const
{
	return MAX_CALLEE_SAVED_REGISTERS;
}

unsigned int CCodeGen_AArch64::GetAvailableCallerSavedRegisterCount() const
{
	return MAX_CALLER_SAVED_REGISTERS;
}

unsigned int CCodeGen_AArch64::GetAvailableMdRegisterCount() const
{
	return MAX_MDREGISTERS;
}

bool CCodeGen_AArch64::Has128BitsCallOperands() const
{
	return true;
}

bool CCodeGen_AArch64::CanHold128BitsReturnValueInRegisters() const
{
	return true;
}

bool CCodeGen_AArch64::SupportsExternalJumps() const
{
	return true;
}

bool CCodeGen_AArch64::SupportsCmpSelect() const
{
	return true;
}

bool CCodeGen_AArch64::SupportsPageAccess() const
{
	return true;
}

uint32 CCodeGen_AArch64::GetPointerSize() const
{
	return 8;
}

void CCodeGen_AArch64::SetStream(Framework::CStream* stream)
{
	m_stream = stream;
	m_assembler.SetStream(stream);
}

void CCodeGen_AArch64::RegisterExternalSymbols(CObjectFile* objectFile) const
{
}

void CCodeGen_AArch64::GenerateCode(const StatementList& statements, unsigned int stackSize)
{
	m_nextTempRegister = 0;
	ResetTempRegisterMdState();
	m_coldPageStubs.clear();
	m_verifiedBaseRegIdx[0] = -1;
	m_verifiedBaseRegIdx[1] = -1;
	m_verifiedBaseLru = 0;
	m_blockUsedVerifiedBase = false;
	m_precomputedPageAddrValid = false;
	m_tbzSafe = (statements.size() < 256);

	//Align stack size (must be aligned on 16 bytes boundary)
	stackSize = (stackSize + 0xF) & ~0xF;

	m_registerSave = GetSavedRegisterList(GetRegisterUsage(statements));

	Emit_Prolog(statements, stackSize);

	auto isTempDeadAfter = [&](CSymbol* tmpSym, StatementList::const_iterator afterIt) {
		for(auto scan = afterIt; scan != statements.end(); ++scan)
		{
			if(scan->src1 && scan->src1->GetSymbol().get() == tmpSym) return false;
			if(scan->src2 && scan->src2->GetSymbol().get() == tmpSym) return false;
			if(scan->src3 && scan->src3->GetSymbol().get() == tmpSym) return false;
			if(scan->dst && scan->dst->GetSymbol().get() == tmpSym) return true;
		}
		return true;
	};

	auto isRegDeadAfter = [&](uint32 regIdx, StatementList::const_iterator afterIt) {
		bool sawBranch = false;
		for(auto scan = afterIt; scan != statements.end(); ++scan)
		{
			if(scan->op == OP_GOTO) return false;
			bool read = false;
			scan->VisitSources([&](const SymbolRefPtr& ref, bool) {
				auto* s = ref->GetSymbol().get();
				if(s->m_type == SYM_REGISTER && s->m_valueLow == regIdx)
				{
					read = true;
				}
			});
			if(read) return false;
			if(!sawBranch && scan->dst && scan->dst->GetSymbol()->m_type == SYM_REGISTER &&
			   scan->dst->GetSymbol()->m_valueLow == regIdx)
			{
				return true;
			}
			if(scan->op == OP_JMP || scan->op == OP_CONDJMP)
			{
				sawBranch = true;
			}
		}
		return true;
	};

	auto getDirectPageAccessSize = [](OPERATION op) -> uint32 {
		switch(op)
		{
		case OP_LOAD8FROMPAGE:
		case OP_STORE8ATPAGE:
			return 1;
		case OP_LOAD16FROMPAGE:
		case OP_STORE16ATPAGE:
			return 2;
		case OP_LOADFROMPAGE:
		case OP_STOREATPAGE:
		case OP_FP_LOADFROMPAGE:
		case OP_FP_STOREATPAGE:
			return 4;
		case OP_LOAD64FROMPAGE:
		case OP_STORE64ATPAGE:
			return 8;
		case OP_MD_LOADFROMPAGE:
		case OP_MD_STOREATPAGE:
			return 16;
		default:
			return 0;
		}
	};

	auto isControlFlowOp = [](OPERATION op) -> bool {
		switch(op)
		{
		case OP_LABEL:
		case OP_JMP:
		case OP_CONDJMP:
		case OP_GOTO:
		case OP_CALL:
		case OP_EXTERNJMP:
		case OP_EXTERNJMP_DYN:
		case OP_EXTERNJMP_REF:
		case OP_EXTERNJMP_CALL:
		case OP_EXTERNJMP_CALL_REF:
		case OP_EXTERNJMP_RAS_CHECK:
			return true;
		default:
			return false;
		}
	};

	auto matchBaseImmPage = [&](StatementList::const_iterator cur, uint32& outRegIdx, uint32& outImm,
	                            StatementList::const_iterator& outPageIt, bool& outFusedAdd) -> bool {
		//Case 1: OP_ADD tmp, baseReg(SYM_REGISTER), cst; OP_*PAGE(..., tmp, ...)
		auto next1 = std::next(cur);
		if(cur->op == OP_ADD && next1 != statements.end() &&
		   cur->dst && cur->src1 && cur->src2 && next1->src1)
		{
			uint32 sz = getDirectPageAccessSize(next1->op);
			if(sz != 0 && next1->pageLookupOffset != 0)
			{
				auto* tmpSym = cur->dst->GetSymbol().get();
				auto* baseSym = cur->src1->GetSymbol().get();
				auto* immSym = cur->src2->GetSymbol().get();
				bool tmpMatchesAddr = (next1->src1->GetSymbol()->m_type == tmpSym->m_type &&
				                       next1->src1->GetSymbol()->m_valueLow == tmpSym->m_valueLow);
				bool tmpNotSrc2 = (!next1->src2 ||
				                   next1->src2->GetSymbol()->m_type != tmpSym->m_type ||
				                   next1->src2->GetSymbol()->m_valueLow != tmpSym->m_valueLow);
				if(baseSym->m_type == SYM_REGISTER &&
				   immSym->m_type == SYM_CONSTANT &&
				   tmpMatchesAddr && tmpNotSrc2 &&
				   immSym->m_valueLow <= 0x0FF8U &&
				   (immSym->m_valueLow & (sz - 1U)) == 0)
				{
					bool deadAddr = false;
					if(tmpSym->m_type == SYM_TEMPORARY)
					{
						deadAddr = isTempDeadAfter(tmpSym, std::next(next1));
					}
					else if(tmpSym->m_type == SYM_REGISTER && tmpSym->m_valueLow != baseSym->m_valueLow)
					{
						bool isStoredRel = false;
						if(next1->pageAccessSync)
						{
							for(const auto& entry : *next1->pageAccessSync)
							{
								if(entry.store && entry.symbol->m_type == SYM_RELATIVE &&
								   entry.reg->m_type == SYM_REGISTER && entry.reg->m_valueLow == tmpSym->m_valueLow)
								{
									isStoredRel = true;
									break;
								}
							}
						}
						if(!isStoredRel)
						{
							bool overwrittenByPage = (next1->dst &&
							                          next1->dst->GetSymbol()->m_type == SYM_REGISTER &&
							                          next1->dst->GetSymbol()->m_valueLow == tmpSym->m_valueLow);
							deadAddr = overwrittenByPage || isRegDeadAfter(tmpSym->m_valueLow, std::next(next1));
						}
					}
					if(deadAddr)
					{
						outRegIdx = baseSym->m_valueLow;
						outImm = immSym->m_valueLow;
						outPageIt = next1;
						outFusedAdd = true;
						return true;
					}
				}
			}
		}
		//Case 2: OP_*PAGE(..., baseReg(SYM_REGISTER), ...) with imm = 0
		uint32 sz = getDirectPageAccessSize(cur->op);
		if(sz != 0 && cur->pageLookupOffset != 0 && cur->src1)
		{
			auto* baseSym = cur->src1->GetSymbol().get();
			if(baseSym->m_type == SYM_REGISTER)
			{
				outRegIdx = baseSym->m_valueLow;
				outImm = 0;
				outPageIt = cur;
				outFusedAdd = false;
				return true;
			}
		}
		return false;
	};

	auto countUpcomingBaseUses = [&](StatementList::const_iterator startIt, uint32 targetRegIdx) -> uint32 {
		uint32 count = 0;
		for(auto scan = startIt; scan != statements.end() && count < 3; ++scan)
		{
			if(isControlFlowOp(scan->op)) break;
			uint32 rIdx = 0, imm = 0;
			StatementList::const_iterator pIt;
			bool fusedAdd = false;
			if(matchBaseImmPage(scan, rIdx, imm, pIt, fusedAdd))
			{
				if(rIdx == targetRegIdx) count++;
				if(pIt->dst && pIt->dst->GetSymbol()->m_type == SYM_REGISTER &&
				   pIt->dst->GetSymbol()->m_valueLow == targetRegIdx)
				{
					break;
				}
				scan = pIt;
				continue;
			}
			if(scan->dst && scan->dst->GetSymbol()->m_type == SYM_REGISTER &&
			   scan->dst->GetSymbol()->m_valueLow == targetRegIdx)
			{
				break;
			}
		}
		return count;
	};

	for(auto it = statements.begin(); it != statements.end(); ++it)
	{
		m_tempMdUsedMask = 0;
		//Direct-RAM verified base pointer caching in 2-slot LRU (x8, x17): cuts 4-insn -> 2-insn (cbz + [xBase, #imm]).
		if(m_fixedFrameRamBasePinned)
		{
			static constexpr CAArch64Assembler::REGISTER64 kVerifiedBaseRegs[2] = {
				CAArch64Assembler::x8, CAArch64Assembler::x17
			};
			uint32 baseRegIdx = 0;
			uint32 baseImm = 0;
			StatementList::const_iterator pageIt;
			bool fusedAdd = false;
			if(matchBaseImmPage(it, baseRegIdx, baseImm, pageIt, fusedAdd))
			{
				int hitSlot = -1;
				if(m_verifiedBaseRegIdx[0] == static_cast<int>(baseRegIdx)) hitSlot = 0;
				else if(m_verifiedBaseRegIdx[1] == static_cast<int>(baseRegIdx)) hitSlot = 1;

				if(hitSlot >= 0 || countUpcomingBaseUses(it, baseRegIdx) >= 3)
				{
					uint32 slot = 0;
					if(hitSlot >= 0)
					{
						slot = static_cast<uint32>(hitSlot);
					}
					else
					{
						if(m_verifiedBaseRegIdx[0] == -1) slot = 0;
						else if(m_verifiedBaseRegIdx[1] == -1) slot = 1;
						else slot = m_verifiedBaseLru ^ 1U;
						EnsureVerifiedBasePtr(slot, baseRegIdx);
					}
					m_verifiedBaseLru = slot;

					//Also triple-fuse Pattern D: (OP_ADD +) OP_LOAD64FROMPAGE tmp64; OP_MOV rel64, tmp64
					//Or Pattern E: (OP_ADD +) OP_LOADFROMPAGE rel[off]; OP_SRA tmp, rel[off], 31; OP_MOV rel[off+4], tmp
					CSymbol* dstOverride = nullptr;
					bool signExtToRel64 = false;
					auto advanceTo = pageIt;
					auto afterPage = std::next(pageIt);
					if(pageIt->op == OP_LOAD64FROMPAGE && afterPage != statements.end() &&
					   afterPage->op == OP_MOV && pageIt->dst && afterPage->dst && afterPage->src1)
					{
						auto* tmpSym = pageIt->dst->GetSymbol().get();
						auto* relSym = afterPage->dst->GetSymbol().get();
						if(tmpSym->m_type == SYM_TEMPORARY64 &&
						   relSym->m_type == SYM_RELATIVE64 &&
						   afterPage->src1->GetSymbol().get() == tmpSym &&
						   isTempDeadAfter(tmpSym, std::next(afterPage)))
						{
							dstOverride = relSym;
							advanceTo = afterPage;
						}
					}
					else if(pageIt->op == OP_LOADFROMPAGE && afterPage != statements.end())
					{
						auto afterPage2 = std::next(afterPage);
						if(afterPage2 != statements.end() &&
						   afterPage->op == OP_SRA && afterPage2->op == OP_MOV &&
						   pageIt->dst && afterPage->dst && afterPage->src1 && afterPage->src2 &&
						   afterPage2->dst && afterPage2->src1)
						{
							auto* loDst = pageIt->dst->GetSymbol().get();
							auto* tmpSym = afterPage->dst->GetSymbol().get();
							auto* saSym = afterPage->src2->GetSymbol().get();
							auto* hiDst = afterPage2->dst->GetSymbol().get();
							if(loDst->m_type == SYM_RELATIVE &&
							   (loDst->m_valueLow & 7U) == 0 && loDst->m_valueLow < 32760 &&
							   afterPage->src1->GetSymbol().get() == loDst &&
							   saSym->m_type == SYM_CONSTANT && saSym->m_valueLow == 31 &&
							   afterPage2->src1->GetSymbol()->m_type == tmpSym->m_type &&
							   afterPage2->src1->GetSymbol()->m_valueLow == tmpSym->m_valueLow &&
							   hiDst->m_type == SYM_RELATIVE && hiDst->m_valueLow == loDst->m_valueLow + 4 &&
							   ((tmpSym->m_type == SYM_TEMPORARY && isTempDeadAfter(tmpSym, std::next(afterPage2))) ||
							    (tmpSym->m_type == SYM_REGISTER && isRegDeadAfter(tmpSym->m_valueLow, std::next(afterPage2)))))
							{
								signExtToRel64 = true;
								advanceTo = afterPage2;
							}
						}
					}
					bool paired = false;
					if(!signExtToRel64 && !dstOverride &&
					   (pageIt->op == OP_LOADFROMPAGE || pageIt->op == OP_STOREATPAGE) &&
					   (baseImm & 3U) == 0 && baseImm <= 252U)
					{
						bool writesBase1 = (pageIt->dst && pageIt->dst->GetSymbol()->m_type == SYM_REGISTER &&
						                    pageIt->dst->GetSymbol()->m_valueLow == baseRegIdx);
						auto after1 = std::next(pageIt);
						if(!writesBase1 && after1 != statements.end())
						{
							uint32 baseRegIdx2 = 0, baseImm2 = 0;
							StatementList::const_iterator pageIt2;
							bool fusedAdd2 = false;
							if(matchBaseImmPage(after1, baseRegIdx2, baseImm2, pageIt2, fusedAdd2) &&
							   baseRegIdx2 == baseRegIdx &&
							   pageIt2->op == pageIt->op &&
							   baseImm2 == (baseImm + 4U))
							{
								if(pageIt->op == OP_LOADFROMPAGE)
								{
									auto* d1 = pageIt->dst->GetSymbol().get();
									auto* d2 = pageIt2->dst->GetSymbol().get();
									if(d1->m_type == SYM_REGISTER && d2->m_type == SYM_REGISTER &&
									   d1->m_valueLow != d2->m_valueLow)
									{
										Emit_PageAccessBaseImmPair(*pageIt, *pageIt2, g_registers[baseRegIdx], baseImm, kVerifiedBaseRegs[slot]);
										if(d2->m_valueLow == baseRegIdx)
										{
											if(m_verifiedBaseRegIdx[0] == static_cast<int>(baseRegIdx)) m_verifiedBaseRegIdx[0] = -1;
											if(m_verifiedBaseRegIdx[1] == static_cast<int>(baseRegIdx)) m_verifiedBaseRegIdx[1] = -1;
										}
										it = pageIt2;
										paired = true;
									}
								}
								else if(pageIt2->src2 && pageIt2->src2->GetSymbol()->m_type == SYM_REGISTER)
								{
									Emit_PageAccessBaseImmPair(*pageIt, *pageIt2, g_registers[baseRegIdx], baseImm, kVerifiedBaseRegs[slot]);
									it = pageIt2;
									paired = true;
								}
							}
						}
					}
					if(!paired)
					{
						Emit_PageAccessBaseImm(*pageIt, g_registers[baseRegIdx], baseImm, kVerifiedBaseRegs[slot], dstOverride, signExtToRel64);
						if(pageIt->dst && pageIt->dst->GetSymbol()->m_type == SYM_REGISTER)
						{
							int dstIdx = static_cast<int>(pageIt->dst->GetSymbol()->m_valueLow);
							if(m_verifiedBaseRegIdx[0] == dstIdx) m_verifiedBaseRegIdx[0] = -1;
							if(m_verifiedBaseRegIdx[1] == dstIdx) m_verifiedBaseRegIdx[1] = -1;
						}
						it = advanceTo;
					}
					continue;
				}
			}
		}

		//Post-regalloc 64-bit store combining & stack-spill fusion patterns.
		auto next1 = std::next(it);
		if(next1 != statements.end())
		{
			//Pattern F: Single-use OP_ADD tmp, base(REG/REL), cst; OP_*PAGE(tmp) -> compute address in scratch reg (zero stack spill/reload).
			if(it->op == OP_ADD && getDirectPageAccessSize(next1->op) != 0 &&
			   it->dst && it->src1 && it->src2 && next1->src1)
			{
				auto* tmpSym = it->dst->GetSymbol().get();
				auto* baseSym = it->src1->GetSymbol().get();
				auto* immSym = it->src2->GetSymbol().get();
				if(tmpSym->m_type == SYM_TEMPORARY &&
				   (baseSym->m_type == SYM_REGISTER || baseSym->m_type == SYM_RELATIVE) &&
				   immSym->m_type == SYM_CONSTANT &&
				   next1->src1->GetSymbol().get() == tmpSym &&
				   (!next1->src2 || next1->src2->GetSymbol().get() != tmpSym) &&
				   isTempDeadAfter(tmpSym, std::next(next1)))
				{
					auto addrReg = GetNextTempRegister();
					auto baseReg = PrepareSymbolRegisterUse(baseSym, addrReg);
					ADDSUB_IMM_PARAMS addSubImm;
					if(immSym->m_valueLow == 0)
					{
						if(addrReg != baseReg) m_assembler.Mov(addrReg, baseReg);
					}
					else if(TryGetAddSubImmParams(immSym->m_valueLow, addSubImm))
					{
						m_assembler.Add(addrReg, baseReg, addSubImm.imm, addSubImm.shiftType);
					}
					else if(TryGetAddSubImmParams(-static_cast<int32>(immSym->m_valueLow), addSubImm))
					{
						m_assembler.Sub(addrReg, baseReg, addSubImm.imm, addSubImm.shiftType);
					}
					else
					{
						auto cstReg = GetNextTempRegister();
						LoadConstantInRegister(cstReg, immSym->m_valueLow);
						m_assembler.Add(addrReg, baseReg, cstReg);
					}
					m_precomputedPageAddrValid = true;
					m_precomputedPageAddrReg = addrReg;
					it = next1;
					//Fall through to Pattern D/E or normal page-access dispatch on *it
					next1 = std::next(it);
				}
			}

			//Pattern J: OP_AND tmp, x, singleBitCst; OP_CONDJMP(tmp, EQ/NE, 0) -> single TBZ/TBNZ (BC1F/BC1T & bit-test branches).
			if(m_tbzSafe && next1 != statements.end() && it->op == OP_AND && next1->op == OP_CONDJMP &&
			   it->dst && it->src1 && it->src2 && next1->src1 && next1->src2)
			{
				auto* tmpSym = it->dst->GetSymbol().get();
				auto* maskSym = it->src2->GetSymbol().get();
				auto* cmpCst = next1->src2->GetSymbol().get();
				bool tmpMatches = (next1->src1->GetSymbol()->m_type == tmpSym->m_type &&
				                   next1->src1->GetSymbol()->m_valueLow == tmpSym->m_valueLow);
				bool tmpDead = (tmpSym->m_type == SYM_TEMPORARY && isTempDeadAfter(tmpSym, std::next(next1))) ||
				               (tmpSym->m_type == SYM_REGISTER && isRegDeadAfter(tmpSym->m_valueLow, std::next(next1)));
				if(tmpMatches && tmpDead &&
				   maskSym->m_type == SYM_CONSTANT && maskSym->m_valueLow != 0 &&
				   ((maskSym->m_valueLow & (maskSym->m_valueLow - 1U)) == 0) &&
				   cmpCst->m_type == SYM_CONSTANT && cmpCst->m_valueLow == 0 &&
				   (next1->jmpCondition == CONDITION_EQ || next1->jmpCondition == CONDITION_NE))
				{
					uint8 bit = 0;
					uint32 m = maskSym->m_valueLow;
					while((m & 1U) == 0)
					{
						m >>= 1;
						bit++;
					}
					ResetTempRegisterMdState();
					auto src1Reg = PrepareSymbolRegisterUse(it->src1->GetSymbol().get(), GetNextTempRegister());
					auto label = GetLabel(next1->jmpBlock);
					if(next1->jmpCondition == CONDITION_EQ)
					{
						m_assembler.Tbz(src1Reg, bit, label);
					}
					else
					{
						m_assembler.Tbnz(src1Reg, bit, label);
					}
					m_verifiedBaseRegIdx[0] = -1;
					m_verifiedBaseRegIdx[1] = -1;
					it = next1;
					continue;
				}
			}

			//Pattern G: OP_CMP tmp, a, b; OP_CONDJMP(tmp, NE/EQ, 0) -> direct CMP + B.<cc> (zero CSET, zero stack spill/reload).
			if(next1 != statements.end() && it->op == OP_CMP && next1->op == OP_CONDJMP &&
			   it->dst && it->src1 && it->src2 && next1->src1 && next1->src2)
			{
				auto* tmpSym = it->dst->GetSymbol().get();
				auto* cmpCst = next1->src2->GetSymbol().get();
				bool tmpMatches = (next1->src1->GetSymbol()->m_type == tmpSym->m_type &&
				                   next1->src1->GetSymbol()->m_valueLow == tmpSym->m_valueLow);
				bool tmpDead = (tmpSym->m_type == SYM_TEMPORARY && isTempDeadAfter(tmpSym, std::next(next1))) ||
				               (tmpSym->m_type == SYM_REGISTER && isRegDeadAfter(tmpSym->m_valueLow, std::next(next1)));
				if(tmpMatches && tmpDead &&
				   cmpCst->m_type == SYM_CONSTANT && cmpCst->m_valueLow == 0 &&
				   (next1->jmpCondition == CONDITION_NE || next1->jmpCondition == CONDITION_EQ))
				{
					auto invertCond = [](Jitter::CONDITION c) -> Jitter::CONDITION {
						switch(c)
						{
						case CONDITION_EQ: return CONDITION_NE;
						case CONDITION_NE: return CONDITION_EQ;
						case CONDITION_LT: return CONDITION_GE;
						case CONDITION_LE: return CONDITION_GT;
						case CONDITION_GT: return CONDITION_LE;
						case CONDITION_GE: return CONDITION_LT;
						case CONDITION_BL: return CONDITION_AE;
						case CONDITION_BE: return CONDITION_AB;
						case CONDITION_AB: return CONDITION_BE;
						case CONDITION_AE: return CONDITION_BL;
						default: return CONDITION_NEVER;
						}
					};
					Jitter::CONDITION effCond = (next1->jmpCondition == CONDITION_NE) ? it->jmpCondition : invertCond(it->jmpCondition);
					if(effCond != CONDITION_NEVER)
					{
						ResetTempRegisterMdState();
						auto* src1 = it->src1->GetSymbol().get();
						auto* src2 = it->src2->GetSymbol().get();
						auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
						if(src2->m_type == SYM_CONSTANT)
						{
							ADDSUB_IMM_PARAMS addSubImm;
							if(TryGetAddSubImmParams(src2->m_valueLow, addSubImm))
							{
								m_assembler.Cmp(src1Reg, addSubImm.imm, addSubImm.shiftType);
							}
							else if(TryGetAddSubImmParams(-static_cast<int32>(src2->m_valueLow), addSubImm))
							{
								m_assembler.Cmn(src1Reg, addSubImm.imm, addSubImm.shiftType);
							}
							else
							{
								auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
								m_assembler.Cmp(src1Reg, src2Reg);
							}
						}
						else
						{
							auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
							m_assembler.Cmp(src1Reg, src2Reg);
						}
						m_assembler.BCc(GetConditionCode(effCond), GetLabel(next1->jmpBlock));
						m_verifiedBaseRegIdx[0] = -1;
						m_verifiedBaseRegIdx[1] = -1;
						it = next1;
						continue;
					}
				}
			}

			//Pattern D: OP_LOAD64FROMPAGE tmp64, ...; OP_MOV rel64, tmp64 -> store directly to rel64 (skip stack round-trip)
			if(next1 != statements.end() && it->op == OP_LOAD64FROMPAGE && next1->op == OP_MOV &&
			   it->dst && next1->dst && next1->src1)
			{
				auto* tmpSym = it->dst->GetSymbol().get();
				auto* relSym = next1->dst->GetSymbol().get();
				if(tmpSym->m_type == SYM_TEMPORARY64 &&
				   relSym->m_type == SYM_RELATIVE64 &&
				   next1->src1->GetSymbol().get() == tmpSym &&
				   isTempDeadAfter(tmpSym, std::next(next1)))
				{
					Emit_PageAccess64Impl(*it, relSym);
					it = next1;
					continue;
				}
			}

			//Pattern E (unfused base): OP_LOADFROMPAGE rel[off]; OP_SRA tmp, rel[off], 31; OP_MOV rel[off+4], tmp -> SXTW + STR x
			auto next2 = (next1 != statements.end()) ? std::next(next1) : statements.end();
			if(next1 != statements.end() && it->op == OP_LOADFROMPAGE && next2 != statements.end() &&
			   next1->op == OP_SRA && next2->op == OP_MOV &&
			   it->dst && next1->dst && next1->src1 && next1->src2 && next2->dst && next2->src1)
			{
				auto* loDst = it->dst->GetSymbol().get();
				auto* tmpSym = next1->dst->GetSymbol().get();
				auto* saSym = next1->src2->GetSymbol().get();
				auto* hiDst = next2->dst->GetSymbol().get();
				if(loDst->m_type == SYM_RELATIVE &&
				   (loDst->m_valueLow & 7U) == 0 && loDst->m_valueLow < 32760 &&
				   next1->src1->GetSymbol().get() == loDst &&
				   saSym->m_type == SYM_CONSTANT && saSym->m_valueLow == 31 &&
				   next2->src1->GetSymbol()->m_type == tmpSym->m_type &&
				   next2->src1->GetSymbol()->m_valueLow == tmpSym->m_valueLow &&
				   hiDst->m_type == SYM_RELATIVE && hiDst->m_valueLow == loDst->m_valueLow + 4 &&
				   ((tmpSym->m_type == SYM_TEMPORARY && isTempDeadAfter(tmpSym, std::next(next2))) ||
				    (tmpSym->m_type == SYM_REGISTER && isRegDeadAfter(tmpSym->m_valueLow, std::next(next2)))))
				{
					Emit_PageAccessImpl(*it, true);
					it = next2;
					continue;
				}
			}

			//Pattern A1: SRA tmp, reg, 31; MOV rel[off+4], tmp; MOV rel[off], reg -> SXTW x9, reg; STR x9, [x19, #off]
			if(next2 != statements.end() &&
			   it->op == OP_SRA && next1->op == OP_MOV && next2->op == OP_MOV &&
			   it->dst && it->src1 && it->src2 && next1->dst && next1->src1 && next2->dst && next2->src1)
			{
				auto* tmpSym = it->dst->GetSymbol().get();
				auto* srcSym = it->src1->GetSymbol().get();
				auto* saSym = it->src2->GetSymbol().get();
				auto* hiDst = next1->dst->GetSymbol().get();
				auto* loDst = next2->dst->GetSymbol().get();
				if(srcSym->m_type == SYM_REGISTER &&
				   saSym->m_type == SYM_CONSTANT && saSym->m_valueLow == 31 &&
				   next1->src1->GetSymbol()->m_type == tmpSym->m_type &&
				   next1->src1->GetSymbol()->m_valueLow == tmpSym->m_valueLow &&
				   next2->src1->GetSymbol()->m_type == SYM_REGISTER &&
				   next2->src1->GetSymbol()->m_valueLow == srcSym->m_valueLow &&
				   hiDst->m_type == SYM_RELATIVE && loDst->m_type == SYM_RELATIVE &&
				   (loDst->m_valueLow & 7U) == 0 && hiDst->m_valueLow == loDst->m_valueLow + 4 &&
				   loDst->m_valueLow < 32760 &&
				   ((tmpSym->m_type == SYM_TEMPORARY && isTempDeadAfter(tmpSym, std::next(next2))) ||
				    (tmpSym->m_type == SYM_REGISTER && tmpSym->m_valueLow != srcSym->m_valueLow && isRegDeadAfter(tmpSym->m_valueLow, std::next(next2)))))
				{
					auto tmp64 = GetNextTempRegister64();
					m_assembler.Sxtw(tmp64, g_registers[srcSym->m_valueLow]);
					m_assembler.Str(tmp64, g_baseRegister, loDst->m_valueLow);
					it = next2;
					continue;
				}
			}

			//Pattern A2: MOV rel[off], reg; SRA tmp, reg, 31; MOV rel[off+4], tmp -> SXTW x9, reg; STR x9, [x19, #off]
			if(next2 != statements.end() &&
			   it->op == OP_MOV && next1->op == OP_SRA && next2->op == OP_MOV &&
			   it->dst && it->src1 && next1->dst && next1->src1 && next1->src2 && next2->dst && next2->src1)
			{
				auto* loDst = it->dst->GetSymbol().get();
				auto* srcSym = it->src1->GetSymbol().get();
				auto* tmpSym = next1->dst->GetSymbol().get();
				auto* saSym = next1->src2->GetSymbol().get();
				auto* hiDst = next2->dst->GetSymbol().get();
				if(srcSym->m_type == SYM_REGISTER &&
				   saSym->m_type == SYM_CONSTANT && saSym->m_valueLow == 31 &&
				   next1->src1->GetSymbol()->m_type == SYM_REGISTER &&
				   next1->src1->GetSymbol()->m_valueLow == srcSym->m_valueLow &&
				   next2->src1->GetSymbol()->m_type == tmpSym->m_type &&
				   next2->src1->GetSymbol()->m_valueLow == tmpSym->m_valueLow &&
				   hiDst->m_type == SYM_RELATIVE && loDst->m_type == SYM_RELATIVE &&
				   (loDst->m_valueLow & 7U) == 0 && hiDst->m_valueLow == loDst->m_valueLow + 4 &&
				   loDst->m_valueLow < 32760 &&
				   ((tmpSym->m_type == SYM_TEMPORARY && isTempDeadAfter(tmpSym, std::next(next2))) ||
				    (tmpSym->m_type == SYM_REGISTER && tmpSym->m_valueLow != srcSym->m_valueLow && isRegDeadAfter(tmpSym->m_valueLow, std::next(next2)))))
				{
					auto tmp64 = GetNextTempRegister64();
					m_assembler.Sxtw(tmp64, g_registers[srcSym->m_valueLow]);
					m_assembler.Str(tmp64, g_baseRegister, loDst->m_valueLow);
					it = next2;
					continue;
				}
			}

			//Pattern H: Spilled temp compute -> MOV rel, tmp: write directly to rel (eliminates stack spill + reload).
			if(next1 != statements.end() && next1->op == OP_MOV && it->dst && next1->dst && next1->src1)
			{
				auto isFusableComputeOp = [](OPERATION op) {
					switch(op)
					{
					case OP_ADD: case OP_SUB: case OP_AND: case OP_OR: case OP_XOR: case OP_NOT:
					case OP_SLL: case OP_SRL: case OP_SRA: case OP_LZC: case OP_CMP:
					case OP_MUL: case OP_MULS:
					case OP_ADD64: case OP_SUB64: case OP_AND64:
					case OP_SLL64: case OP_SRL64: case OP_SRA64:
					case OP_EXTLOW64: case OP_EXTHIGH64: case OP_MERGETO64:
					case OP_FP_ADD_S: case OP_FP_SUB_S: case OP_FP_MUL_S: case OP_FP_DIV_S:
					case OP_FP_ABS_S: case OP_FP_NEG_S: case OP_FP_SQRT_S: case OP_FP_MIN_S: case OP_FP_MAX_S:
					case OP_FP_CLAMP_S: case OP_FP_CMP_S:
					case OP_FP_TOINT32_TRUNC_S: case OP_FP_TOSINGLE_I32:
					case OP_MD_ADD_S: case OP_MD_SUB_S: case OP_MD_MUL_S: case OP_MD_DIV_S:
					case OP_MD_MIN_S: case OP_MD_MAX_S: case OP_MD_ABS_S: case OP_MD_NEG_S: case OP_MD_CLAMP_S:
					case OP_MD_ADD_W: case OP_MD_SUB_W: case OP_MD_ADD_H: case OP_MD_SUB_H:
					case OP_MD_ADD_B: case OP_MD_SUB_B:
					case OP_MD_SLLW: case OP_MD_SRLW: case OP_MD_SRAW:
					case OP_MD_AND: case OP_MD_OR: case OP_MD_XOR:
						return true;
					default:
						return false;
					}
				};
				auto* tmpSym = it->dst->GetSymbol().get();
				auto* relSym = next1->dst->GetSymbol().get();
				bool matchingTypes =
				    (tmpSym->m_type == SYM_TEMPORARY && relSym->m_type == SYM_RELATIVE) ||
				    (tmpSym->m_type == SYM_TEMPORARY64 && relSym->m_type == SYM_RELATIVE64) ||
				    (tmpSym->m_type == SYM_FP_TEMPORARY32 && relSym->m_type == SYM_FP_RELATIVE32) ||
				    (tmpSym->m_type == SYM_TEMPORARY128 && relSym->m_type == SYM_RELATIVE128);
				if(matchingTypes && isFusableComputeOp(it->op) &&
				   next1->src1->GetSymbol().get() == tmpSym &&
				   isTempDeadAfter(tmpSym, std::next(next1)))
				{
					STATEMENT fused = *it;
					fused.dst = next1->dst;
					auto begin = m_matchers.lower_bound(fused.op);
					auto end = m_matchers.upper_bound(fused.op);
					bool matched = false;
					for(auto matchIterator(begin); matchIterator != end; matchIterator++)
					{
						const MATCHER& matcher(matchIterator->second);
						if(!SymbolMatches(matcher.dstType, fused.dst)) continue;
						if(!SymbolMatches(matcher.src1Type, fused.src1)) continue;
						if(!SymbolMatches(matcher.src2Type, fused.src2)) continue;
						if(!SymbolMatches(matcher.src3Type, fused.src3)) continue;
						matcher.emitter(fused);
						matched = true;
						break;
					}
					if(matched)
					{
						it = next1;
						continue;
					}
				}
			}

			//Pattern B & C: Adjacent 32-bit MOVs to aligned 64-bit pair rel[off] and rel[off+4]
			if(next1 != statements.end() && it->op == OP_MOV && next1->op == OP_MOV && it->dst && it->src1 && next1->dst && next1->src1)
			{
				auto* d0 = it->dst->GetSymbol().get();
				auto* d1 = next1->dst->GetSymbol().get();
				auto* s0 = it->src1->GetSymbol().get();
				auto* s1 = next1->src1->GetSymbol().get();
				if(d0->m_type == SYM_RELATIVE && d1->m_type == SYM_RELATIVE)
				{
					CSymbol* loSrc = nullptr;
					CSymbol* hiSrc = nullptr;
					uint32 baseOff = 0;
					if((d0->m_valueLow & 7U) == 0 && d1->m_valueLow == d0->m_valueLow + 4)
					{
						baseOff = d0->m_valueLow;
						loSrc = s0;
						hiSrc = s1;
					}
					else if((d1->m_valueLow & 7U) == 0 && d0->m_valueLow == d1->m_valueLow + 4)
					{
						baseOff = d1->m_valueLow;
						loSrc = s1;
						hiSrc = s0;
					}
					if(loSrc && hiSrc && baseOff < 32760)
					{
						//Two register writes to an aligned 64-bit pair: combine into a single STP.
						if(loSrc->m_type == SYM_REGISTER && hiSrc->m_type == SYM_REGISTER && baseOff <= 252)
						{
							m_assembler.Stp(g_registers[loSrc->m_valueLow], g_registers[hiSrc->m_valueLow], g_baseRegister, static_cast<int32>(baseOff));
							it = next1;
							continue;
						}
						//Zero-extended register write: 32-bit AArch64 regs already have upper 32 bits zero.
						if(hiSrc->m_type == SYM_CONSTANT && hiSrc->m_valueLow == 0 && loSrc->m_type == SYM_REGISTER)
						{
							auto reg64 = static_cast<CAArch64Assembler::REGISTER64>(g_registers[loSrc->m_valueLow]);
							m_assembler.Str(reg64, g_baseRegister, baseOff);
							it = next1;
							continue;
						}
						//Constant pair writes (zero, zero-extended, or sign-extended negative)
						if(hiSrc->m_type == SYM_CONSTANT && loSrc->m_type == SYM_CONSTANT)
						{
							if(hiSrc->m_valueLow == 0 && loSrc->m_valueLow == 0)
							{
								m_assembler.Str(CAArch64Assembler::xZR, g_baseRegister, baseOff);
								it = next1;
								continue;
							}
							if(hiSrc->m_valueLow == 0)
							{
								auto tmp32 = GetNextTempRegister();
								LoadConstantInRegister(tmp32, loSrc->m_valueLow);
								m_assembler.Str(static_cast<CAArch64Assembler::REGISTER64>(tmp32), g_baseRegister, baseOff);
								it = next1;
								continue;
							}
							if(hiSrc->m_valueLow == 0xFFFFFFFFU && static_cast<int32>(loSrc->m_valueLow) < 0)
							{
								auto tmp32 = GetNextTempRegister();
								auto tmp64 = static_cast<CAArch64Assembler::REGISTER64>(tmp32);
								LoadConstantInRegister(tmp32, loSrc->m_valueLow);
								m_assembler.Sxtw(tmp64, tmp32);
								m_assembler.Str(tmp64, g_baseRegister, baseOff);
								it = next1;
								continue;
							}
						}
					}
				}
			}
		}

		const auto& statement = *it;
		bool found = false;
		auto begin = m_matchers.lower_bound(statement.op);
		auto end = m_matchers.upper_bound(statement.op);

		for(auto matchIterator(begin); matchIterator != end; matchIterator++)
		{
			const MATCHER& matcher(matchIterator->second);
			if(!SymbolMatches(matcher.dstType, statement.dst)) continue;
			if(!SymbolMatches(matcher.src1Type, statement.src1)) continue;
			if(!SymbolMatches(matcher.src2Type, statement.src2)) continue;
			if(!SymbolMatches(matcher.src3Type, statement.src3)) continue;
			matcher.emitter(statement);
			found = true;
			break;
		}
		assert(found);
		if(!found)
		{
			throw std::runtime_error("No suitable emitter found for statement.");
		}
		if(isControlFlowOp(statement.op))
		{
			m_verifiedBaseRegIdx[0] = -1;
			m_verifiedBaseRegIdx[1] = -1;
		}
		else if(statement.dst && statement.dst->GetSymbol()->m_type == SYM_REGISTER)
		{
			int dstIdx = static_cast<int>(statement.dst->GetSymbol()->m_valueLow);
			if(m_verifiedBaseRegIdx[0] == dstIdx) m_verifiedBaseRegIdx[0] = -1;
			if(m_verifiedBaseRegIdx[1] == dstIdx) m_verifiedBaseRegIdx[1] = -1;
		}
	}

	Emit_Epilog();
	if(m_fixedFrameExit)
	{
		Emit_FixedFrameExit();
	}
	else
	{
		m_assembler.Ret();
	}

	EmitColdPageStubs();

	m_assembler.ResolveLabelReferences();
	m_coldPageStubs.clear();
	m_assembler.ClearLabels();
	m_assembler.ResolveLiteralReferences();
	m_labels.clear();
}

uint32 CCodeGen_AArch64::GetMaxParamSpillSize(const StatementList& statements)
{
	uint32 maxParamSpillSize = 0;
	uint32 currParamSpillSize = 0;
	for(const auto& statement : statements)
	{
		switch(statement.op)
		{
		case OP_PARAM:
		case OP_PARAM_RET:
		{
			CSymbol* src1 = statement.src1->GetSymbol().get();
			switch(src1->m_type)
			{
			case SYM_REGISTER128:
				currParamSpillSize += 16;
				break;
			default:
				break;
			}
		}
		break;
		case OP_CALL:
			maxParamSpillSize = std::max<uint32>(currParamSpillSize, maxParamSpillSize);
			currParamSpillSize = 0;
			break;
		default:
			break;
		}
	}
	return maxParamSpillSize;
}

CAArch64Assembler::REGISTER32 CCodeGen_AArch64::GetNextTempRegister()
{
	auto result = g_tempRegisters[m_nextTempRegister];
	m_nextTempRegister++;
	m_nextTempRegister %= MAX_TEMP_REGS;
	return result;
}

CAArch64Assembler::REGISTER64 CCodeGen_AArch64::GetNextTempRegister64()
{
	auto result = g_tempRegisters64[m_nextTempRegister];
	m_nextTempRegister++;
	m_nextTempRegister %= MAX_TEMP_REGS;
	return result;
}

CAArch64Assembler::REGISTERMD CCodeGen_AArch64::GetNextTempRegisterMd()
{
	int chosen = -1;
	//Prefer an unused slot without a cached literal so FP clamp masks stay pinned in v0..v3.
	for(int k = 0; k < MAX_TEMP_MD_REGS; k++)
	{
		int i = (m_nextTempRegisterMd + k) % MAX_TEMP_MD_REGS;
		if(!(m_tempMdUsedMask & (1U << i)) && m_tempRegisterMdLiteral[i] == nullptr)
		{
			chosen = i;
			break;
		}
	}
	if(chosen < 0)
	{
		for(int k = 0; k < MAX_TEMP_MD_REGS; k++)
		{
			int i = (m_nextTempRegisterMd + k) % MAX_TEMP_MD_REGS;
			if(!(m_tempMdUsedMask & (1U << i)))
			{
				chosen = i;
				break;
			}
		}
	}
	if(chosen < 0)
	{
		chosen = static_cast<int>(m_nextTempRegisterMd);
	}
	auto result = g_tempRegistersMd[chosen];
	m_tempRegisterMdLiteral[chosen] = nullptr;
	m_tempMdUsedMask |= (1U << chosen);
	m_nextTempRegisterMd = static_cast<uint32>((chosen + 1) % MAX_TEMP_MD_REGS);
	return result;
}

void CCodeGen_AArch64::LoadMemoryInRegister(CAArch64Assembler::REGISTER32 registerId, CSymbol* src)
{
	switch(src->m_type)
	{
	case SYM_RELATIVE:
		assert((src->m_valueLow & 0x03) == 0x00);
		m_assembler.Ldr(registerId, g_baseRegister, src->m_valueLow);
		break;
	case SYM_TEMPORARY:
		m_assembler.Ldr(registerId, CAArch64Assembler::xSP, src->m_stackLocation);
		break;
	default:
		assert(0);
		break;
	}
}

void CCodeGen_AArch64::StoreRegisterInMemory(CSymbol* dst, CAArch64Assembler::REGISTER32 registerId)
{
	switch(dst->m_type)
	{
	case SYM_RELATIVE:
		assert((dst->m_valueLow & 0x03) == 0x00);
		m_assembler.Str(registerId, g_baseRegister, dst->m_valueLow);
		break;
	case SYM_TEMPORARY:
		m_assembler.Str(registerId, CAArch64Assembler::xSP, dst->m_stackLocation);
		break;
	default:
		assert(0);
		break;
	}
}

void CCodeGen_AArch64::LoadConstantInRegister(CAArch64Assembler::REGISTER32 registerId, uint32 constant)
{
	if((constant & 0x0000FFFF) == constant)
	{
		m_assembler.Movz(registerId, static_cast<uint16>(constant & 0xFFFF), 0);
	}
	else if((constant & 0xFFFF0000) == constant)
	{
		m_assembler.Movz(registerId, static_cast<uint16>(constant >> 16), 1);
	}
	else if((~constant & 0x0000FFFF) == ~constant)
	{
		m_assembler.Movn(registerId, static_cast<uint16>(~constant & 0xFFFF), 0);
	}
	else if((~constant & 0xFFFF0000) == ~constant)
	{
		m_assembler.Movn(registerId, static_cast<uint16>(~constant >> 16), 1);
	}
	else
	{
		m_assembler.Movz(registerId, static_cast<uint16>(constant & 0xFFFF), 0);
		m_assembler.Movk(registerId, static_cast<uint16>(constant >> 16), 1);
	}
}

void CCodeGen_AArch64::LoadMemoryReferenceInRegister(CAArch64Assembler::REGISTER64 registerId, CSymbol* src)
{
	switch(src->m_type)
	{
	case SYM_REL_REFERENCE:
		assert((src->m_valueLow & 0x07) == 0x00);
		m_assembler.Ldr(registerId, g_baseRegister, src->m_valueLow);
		break;
	case SYM_TMP_REFERENCE:
		m_assembler.Ldr(registerId, CAArch64Assembler::xSP, src->m_stackLocation);
		break;
	default:
		assert(false);
		break;
	}
}

void CCodeGen_AArch64::StoreRegisterInTemporaryReference(CSymbol* dst, CAArch64Assembler::REGISTER64 registerId)
{
	assert(dst->m_type == SYM_TMP_REFERENCE);
	m_assembler.Str(registerId, CAArch64Assembler::xSP, dst->m_stackLocation);
}

CAArch64Assembler::REGISTER32 CCodeGen_AArch64::PrepareSymbolRegisterDef(CSymbol* symbol, CAArch64Assembler::REGISTER32 preferedRegister)
{
	switch(symbol->m_type)
	{
	case SYM_REGISTER:
		assert(symbol->m_valueLow < MAX_REGISTERS);
		return g_registers[symbol->m_valueLow];
		break;
	case SYM_TEMPORARY:
	case SYM_RELATIVE:
		return preferedRegister;
		break;
	default:
		throw std::runtime_error("Invalid symbol type.");
		break;
	}
}

CAArch64Assembler::REGISTER32 CCodeGen_AArch64::PrepareSymbolRegisterUse(CSymbol* symbol, CAArch64Assembler::REGISTER32 preferedRegister)
{
	switch(symbol->m_type)
	{
	case SYM_REGISTER:
		assert(symbol->m_valueLow < MAX_REGISTERS);
		return g_registers[symbol->m_valueLow];
		break;
	case SYM_TEMPORARY:
	case SYM_RELATIVE:
		LoadMemoryInRegister(preferedRegister, symbol);
		return preferedRegister;
		break;
	case SYM_CONSTANT:
		LoadConstantInRegister(preferedRegister, symbol->m_valueLow);
		return preferedRegister;
		break;
	default:
		throw std::runtime_error("Invalid symbol type.");
		break;
	}
}

void CCodeGen_AArch64::CommitSymbolRegister(CSymbol* symbol, CAArch64Assembler::REGISTER32 usedRegister)
{
	switch(symbol->m_type)
	{
	case SYM_REGISTER:
		assert(usedRegister == g_registers[symbol->m_valueLow]);
		break;
	case SYM_TEMPORARY:
	case SYM_RELATIVE:
		StoreRegisterInMemory(symbol, usedRegister);
		break;
	default:
		throw std::runtime_error("Invalid symbol type.");
		break;
	}
}

CAArch64Assembler::REGISTER64 CCodeGen_AArch64::PrepareSymbolRegisterDefRef(CSymbol* symbol, CAArch64Assembler::REGISTER64 preferedRegister)
{
	switch(symbol->m_type)
	{
	case SYM_REG_REFERENCE:
		assert(symbol->m_valueLow < MAX_REGISTERS);
		return static_cast<CAArch64Assembler::REGISTER64>(g_registers[symbol->m_valueLow]);
		break;
	case SYM_TMP_REFERENCE:
	case SYM_REL_REFERENCE:
		return preferedRegister;
		break;
	default:
		throw std::runtime_error("Invalid symbol type.");
		break;
	}
}

CAArch64Assembler::REGISTER64 CCodeGen_AArch64::PrepareSymbolRegisterUseRef(CSymbol* symbol, CAArch64Assembler::REGISTER64 preferedRegister)
{
	switch(symbol->m_type)
	{
	case SYM_REG_REFERENCE:
		assert(symbol->m_valueLow < MAX_REGISTERS);
		return static_cast<CAArch64Assembler::REGISTER64>(g_registers[symbol->m_valueLow]);
		break;
	case SYM_TMP_REFERENCE:
	case SYM_REL_REFERENCE:
		LoadMemoryReferenceInRegister(preferedRegister, symbol);
		return preferedRegister;
		break;
	default:
		throw std::runtime_error("Invalid symbol type.");
		break;
	}
}

void CCodeGen_AArch64::CommitSymbolRegisterRef(CSymbol* symbol, CAArch64Assembler::REGISTER64 usedRegister)
{
	switch(symbol->m_type)
	{
	case SYM_REG_REFERENCE:
		assert(usedRegister == g_registers[symbol->m_valueLow]);
		break;
	case SYM_TMP_REFERENCE:
		StoreRegisterInTemporaryReference(symbol, usedRegister);
		break;
	default:
		throw std::runtime_error("Invalid symbol type.");
		break;
	}
}

CAArch64Assembler::REGISTER32 CCodeGen_AArch64::PrepareParam(PARAM_STATE& paramState)
{
	assert(!paramState.prepared);
	paramState.prepared = true;
	if(paramState.index < MAX_PARAM_REGS)
	{
		return g_paramRegisters[paramState.index];
	}
	else
	{
		assert(false);
		return g_paramRegisters[0];
	}
}

CAArch64Assembler::REGISTER64 CCodeGen_AArch64::PrepareParam64(PARAM_STATE& paramState)
{
	assert(!paramState.prepared);
	paramState.prepared = true;
	if(paramState.index < MAX_PARAM_REGS)
	{
		return g_paramRegisters64[paramState.index];
	}
	else
	{
		assert(false);
		return g_paramRegisters64[0];
	}
}

void CCodeGen_AArch64::CommitParam(PARAM_STATE& paramState)
{
	assert(paramState.prepared);
	paramState.prepared = false;
	if(paramState.index < MAX_PARAM_REGS)
	{
		//Nothing to do
	}
	else
	{
		assert(false);
	}
	paramState.index++;
}

void CCodeGen_AArch64::CommitParam64(PARAM_STATE& paramState)
{
	assert(paramState.prepared);
	paramState.prepared = false;
	if(paramState.index < MAX_PARAM_REGS)
	{
		//Nothing to do
	}
	else
	{
		assert(false);
	}
	paramState.index++;
}

bool CCodeGen_AArch64::TryGetAddSubImmParams(uint32 imm, ADDSUB_IMM_PARAMS& params)
{
	if((imm & 0xFFF) == imm)
	{
		params.imm = static_cast<uint16>(imm);
		params.shiftType = CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0;
		return true;
	}
	else if((imm & 0xFFF000) == imm)
	{
		params.imm = static_cast<uint16>(imm >> 12);
		params.shiftType = CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL12;
		return true;
	}
	return false;
}

bool CCodeGen_AArch64::TryGetAddSub64ImmParams(uint64 imm, ADDSUB_IMM_PARAMS& params)
{
	if((imm & 0xFFF) == imm)
	{
		params.imm = static_cast<uint16>(imm);
		params.shiftType = CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0;
		return true;
	}
	else if((imm & 0xFFF000) == imm)
	{
		params.imm = static_cast<uint16>(imm >> 12);
		params.shiftType = CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL12;
		return true;
	}
	return false;
}

bool CCodeGen_AArch64::TryGetLogicalImmParams(uint32 imm, LOGICAL_IMM_PARAMS& params)
{
	//Algorithm from LLVM, 'processLogicalImmediate' function

	if((imm == 0) || (imm == ~0))
	{
		return false;
	}

	int size = 32;
	while(true)
	{
		size /= 2;
		uint32 mask = (1 << size) - 1;
		if((imm & mask) != ((imm >> size) & mask))
		{
			size *= 2;
			break;
		}
		if(size > 2) break;
	}

	uint32 cto = 0, i = 0;
	uint32 mask = (~0) >> (32 - size);
	imm &= mask;

	if(isShiftedMask(imm))
	{
		i = __builtin_ctz(imm);
		cto = __builtin_ctz(~(imm >> i));
	}
	else
	{
		imm |= ~mask;
		if(!isShiftedMask(~imm))
		{
			return false;
		}
		uint32 clo = __builtin_clz(~imm);
		i = 32 - clo;
		cto = clo + __builtin_ctz(~imm) - (32 - size);
	}

	assert(size > i);
	params.immr = (size - i) & (size - 1);

	uint32 nimms = ~(size - 1) << 1;
	nimms |= (cto - 1);

	params.n = ((nimms >> 6) & 1) ^ 1;

	params.imms = nimms & 0x3F;

	return true;
}

void CCodeGen_AArch64::ResetTempRegisterMdState()
{
	m_nextTempRegisterMd = 0;
	m_tempMdUsedMask = 0;
	m_tempRegisterMdLiteral.fill(nullptr);
}

uint16 CCodeGen_AArch64::GetSavedRegisterList(uint32 registerUsage)
{
	uint16 registerSave = 0;
	for(unsigned int i = 0; i < MAX_CALLEE_SAVED_REGISTERS; i++)
	{
		if((1 << i) & registerUsage)
		{
			registerSave |= (1 << (g_registers[i] / 2));
		}
	}
	registerSave |= (1 << (g_baseRegister / 2));
	return registerSave;
}

void CCodeGen_AArch64::GenerateFixedFrame(Framework::CStream& stream, uint32& exitOffset, uint32 ramBaseOffset)
{
	//x19-x28 are the base and allocated registers; x29 and x30 make a frame record for unwinders
	CAArch64Assembler assembler;
	assembler.SetStream(&stream);
	assembler.Stp_PreIdx(CAArch64Assembler::x29, CAArch64Assembler::x30, CAArch64Assembler::xSP, -16);
	assembler.Mov_Sp(CAArch64Assembler::x29, CAArch64Assembler::xSP);
	assembler.Stp_PreIdx(CAArch64Assembler::x19, CAArch64Assembler::x20, CAArch64Assembler::xSP, -16);
	assembler.Stp_PreIdx(CAArch64Assembler::x21, CAArch64Assembler::x22, CAArch64Assembler::xSP, -16);
	assembler.Stp_PreIdx(CAArch64Assembler::x23, CAArch64Assembler::x24, CAArch64Assembler::xSP, -16);
	assembler.Stp_PreIdx(CAArch64Assembler::x25, CAArch64Assembler::x26, CAArch64Assembler::xSP, -16);
	assembler.Stp_PreIdx(CAArch64Assembler::x27, CAArch64Assembler::x28, CAArch64Assembler::xSP, -16);
	assembler.Mov(g_baseRegister, CAArch64Assembler::x0);
	if(ramBaseOffset != 0)
	{
		assembler.Ldr(CAArch64Assembler::x28, g_baseRegister, ramBaseOffset);
	}
	assembler.Br(CAArch64Assembler::x1);
	exitOffset = static_cast<uint32>(stream.Tell());
	//Unwind any pushed hardware-RAS call frames before restoring saved registers.
	assembler.Sub(CAArch64Assembler::xSP, CAArch64Assembler::x29, 80, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	assembler.Ldp_PostIdx(CAArch64Assembler::x27, CAArch64Assembler::x28, CAArch64Assembler::xSP, 16);
	assembler.Ldp_PostIdx(CAArch64Assembler::x25, CAArch64Assembler::x26, CAArch64Assembler::xSP, 16);
	assembler.Ldp_PostIdx(CAArch64Assembler::x23, CAArch64Assembler::x24, CAArch64Assembler::xSP, 16);
	assembler.Ldp_PostIdx(CAArch64Assembler::x21, CAArch64Assembler::x22, CAArch64Assembler::xSP, 16);
	assembler.Ldp_PostIdx(CAArch64Assembler::x19, CAArch64Assembler::x20, CAArch64Assembler::xSP, 16);
	assembler.Ldp_PostIdx(CAArch64Assembler::x29, CAArch64Assembler::x30, CAArch64Assembler::xSP, 16);
	assembler.Ret();
}

void CCodeGen_AArch64::LoadRelocatablePointer64(CAArch64Assembler::REGISTER64 registerId, uintptr_t pointer)
{
	if(m_externalSymbolReferencedHandler)
	{
		auto position = static_cast<uint32>(m_stream->GetLength());
		m_externalSymbolReferencedHandler(pointer, position, CCodeGen::SYMBOL_REF_TYPE::ARMV8_MOVZ_MOVK_64);
		uint64 value = static_cast<uint64>(pointer);
		m_assembler.Movz(registerId, static_cast<uint16>(value >> 0), 0);
		m_assembler.Movk(registerId, static_cast<uint16>(value >> 16), 1);
		m_assembler.Movk(registerId, static_cast<uint16>(value >> 32), 2);
		m_assembler.Movk(registerId, static_cast<uint16>(value >> 48), 3);
	}
	else
	{
		LoadConstant64InRegister(registerId, pointer);
	}
}

void CCodeGen_AArch64::Emit_FixedFrameExit()
{
	LoadRelocatablePointer64(CAArch64Assembler::x16, reinterpret_cast<uintptr_t>(m_fixedFrameExit));
	m_assembler.Br(CAArch64Assembler::x16);
}

void CCodeGen_AArch64::Emit_Prolog(const StatementList& statements, uint32 stackSize)
{
	uint32 maxParamSpillSize = GetMaxParamSpillSize(statements);
	if(m_fixedFrameExit)
	{
		//The entry saved the registers and set the base register
		m_fixedFrameStackAlloc = stackSize + maxParamSpillSize;
		m_paramSpillBase = stackSize;
		if(m_fixedFrameStackAlloc != 0)
		{
			assert(m_fixedFrameStackAlloc < 0x1000);
			m_assembler.Sub(CAArch64Assembler::xSP, CAArch64Assembler::xSP, m_fixedFrameStackAlloc, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
		}
		return;
	}
	m_assembler.Stp_PreIdx(CAArch64Assembler::x29, CAArch64Assembler::x30, CAArch64Assembler::xSP, -16);
	//Preserve saved registers
	for(uint32 i = 0; i < 16; i++)
	{
		if(m_registerSave & (1 << i))
		{
			auto reg0 = static_cast<CAArch64Assembler::REGISTER64>((i * 2) + 0);
			auto reg1 = static_cast<CAArch64Assembler::REGISTER64>((i * 2) + 1);
			m_assembler.Stp_PreIdx(reg0, reg1, CAArch64Assembler::xSP, -16);
		}
	}
	m_assembler.Mov_Sp(CAArch64Assembler::x29, CAArch64Assembler::xSP);
	uint32 totalStackAlloc = stackSize + maxParamSpillSize;
	m_paramSpillBase = stackSize;
	if(totalStackAlloc != 0)
	{
		m_assembler.Sub(CAArch64Assembler::xSP, CAArch64Assembler::xSP, totalStackAlloc, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	}
	m_assembler.Mov(g_baseRegister, CAArch64Assembler::x0);
}

void CCodeGen_AArch64::Emit_Epilog()
{
	if(m_fixedFrameExit)
	{
		if(m_fixedFrameStackAlloc != 0)
		{
			m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, m_fixedFrameStackAlloc, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
		}
		return;
	}
	m_assembler.Mov_Sp(CAArch64Assembler::xSP, CAArch64Assembler::x29);
	//Restore saved registers
	for(int32 i = 15; i >= 0; i--)
	{
		if(m_registerSave & (1 << i))
		{
			auto reg0 = static_cast<CAArch64Assembler::REGISTER64>((i * 2) + 0);
			auto reg1 = static_cast<CAArch64Assembler::REGISTER64>((i * 2) + 1);
			m_assembler.Ldp_PostIdx(reg0, reg1, CAArch64Assembler::xSP, 16);
		}
	}
	m_assembler.Ldp_PostIdx(CAArch64Assembler::x29, CAArch64Assembler::x30, CAArch64Assembler::xSP, 16);
}

CAArch64Assembler::LABEL CCodeGen_AArch64::GetLabel(uint32 blockId)
{
	CAArch64Assembler::LABEL result;
	auto labelIterator(m_labels.find(blockId));
	if(labelIterator == m_labels.end())
	{
		result = m_assembler.CreateLabel();
		m_labels[blockId] = result;
	}
	else
	{
		result = labelIterator->second;
	}
	return result;
}

void CCodeGen_AArch64::MarkLabel(const STATEMENT& statement)
{
	ResetTempRegisterMdState();
	auto label = GetLabel(statement.jmpBlock);
	m_assembler.MarkLabel(label);
}

void CCodeGen_AArch64::Emit_Nop(const STATEMENT&)
{
}

void CCodeGen_AArch64::Emit_Mov_RegReg(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	m_assembler.Mov(g_registers[dst->m_valueLow], g_registers[src1->m_valueLow]);
}

void CCodeGen_AArch64::Emit_Mov_RegMem(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	LoadMemoryInRegister(g_registers[dst->m_valueLow], src1);
}

void CCodeGen_AArch64::Emit_Mov_RegCst(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	assert(dst->m_type == SYM_REGISTER);
	assert(src1->m_type == SYM_CONSTANT);

	LoadConstantInRegister(g_registers[dst->m_valueLow], src1->m_valueLow);
}

void CCodeGen_AArch64::Emit_Mov_MemReg(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	assert(src1->m_type == SYM_REGISTER);

	StoreRegisterInMemory(dst, g_registers[src1->m_valueLow]);
}

void CCodeGen_AArch64::Emit_Mov_MemMem(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	auto tmpReg = GetNextTempRegister();
	LoadMemoryInRegister(tmpReg, src1);
	StoreRegisterInMemory(dst, tmpReg);
}

void CCodeGen_AArch64::Emit_Mov_MemCst(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	assert(src1->m_type == SYM_CONSTANT);

	if(src1->m_valueLow == 0)
	{
		StoreRegisterInMemory(dst, CAArch64Assembler::wZR);
		return;
	}

	auto tmpReg = GetNextTempRegister();
	LoadConstantInRegister(tmpReg, src1->m_valueLow);
	StoreRegisterInMemory(dst, tmpReg);
}

void CCodeGen_AArch64::Emit_Mov_RegRefMemRef(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	assert(dst->m_type == SYM_REG_REFERENCE);

	LoadMemoryReferenceInRegister(static_cast<CAArch64Assembler::REGISTER64>(g_registers[dst->m_valueLow]), src1);
}

void CCodeGen_AArch64::Emit_Mov_MemRefRegRef(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	assert(src1->m_type == SYM_REG_REFERENCE);

	StoreRegisterInTemporaryReference(dst, static_cast<CAArch64Assembler::REGISTER64>(g_registers[src1->m_valueLow]));
}

void CCodeGen_AArch64::Emit_Not_VarVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	m_assembler.Mvn(dstReg, src1Reg);
	CommitSymbolRegister(dst, dstReg);
}

void CCodeGen_AArch64::Emit_Lzc_VarVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	auto dstRegister = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Register = PrepareSymbolRegisterUse(src1, GetNextTempRegister());

	auto set32Label = m_assembler.CreateLabel();
	auto startCountLabel = m_assembler.CreateLabel();
	auto doneLabel = m_assembler.CreateLabel();

	m_assembler.Mov(dstRegister, src1Register);
	m_assembler.Tst(dstRegister, dstRegister);
	m_assembler.BCc(CAArch64Assembler::CONDITION_EQ, set32Label);
	m_assembler.BCc(CAArch64Assembler::CONDITION_PL, startCountLabel);

	//reverse:
	m_assembler.Mvn(dstRegister, dstRegister);
	m_assembler.Tst(dstRegister, dstRegister);
	m_assembler.BCc(CAArch64Assembler::CONDITION_EQ, set32Label);

	//startCount:
	m_assembler.MarkLabel(startCountLabel);
	m_assembler.Clz(dstRegister, dstRegister);
	m_assembler.Sub(dstRegister, dstRegister, 1, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	m_assembler.BCc(CAArch64Assembler::CONDITION_AL, doneLabel);

	//set32:
	m_assembler.MarkLabel(set32Label);
	LoadConstantInRegister(dstRegister, 0x1F);

	//done
	m_assembler.MarkLabel(doneLabel);

	CommitSymbolRegister(dst, dstRegister);
}

void CCodeGen_AArch64::Emit_RelToRef_VarCst(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	assert(src1->m_type == SYM_CONSTANT);

	auto dstReg = PrepareSymbolRegisterDefRef(dst, GetNextTempRegister64());

	ADDSUB_IMM_PARAMS addSubImmParams;
	if(TryGetAddSubImmParams(src1->m_valueLow, addSubImmParams))
	{
		m_assembler.Add(dstReg, g_baseRegister, addSubImmParams.imm, addSubImmParams.shiftType);
	}
	else
	{
		assert(false);
	}

	CommitSymbolRegisterRef(dst, dstReg);
}

void CCodeGen_AArch64::Emit_AddRef_VarVarAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDefRef(dst, GetNextTempRegister64());
	auto src1Reg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());

	m_assembler.Add(dstReg, src1Reg, static_cast<CAArch64Assembler::REGISTER64>(src2Reg));

	CommitSymbolRegisterRef(dst, dstReg);
}

void CCodeGen_AArch64::Emit_IsRefNull_VarVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());

	m_assembler.Tst(addressReg, addressReg);
	m_assembler.Cset(dstReg, CAArch64Assembler::CONDITION_EQ);

	CommitSymbolRegister(dst, dstReg);
}

void CCodeGen_AArch64::Emit_LoadFromRef_VarVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());

	m_assembler.Ldr(dstReg, addressReg, 0);

	CommitSymbolRegister(dst, dstReg);
}

void CCodeGen_AArch64::Emit_LoadFromRef_VarVarAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();
	uint8 scale = static_cast<uint8>(statement.jmpCondition);

	assert((scale == 1) || (scale == 4));

	auto valueReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());

	if(uint32 scaledIndex = (src2->m_valueLow * scale); src2->IsConstant() && (scaledIndex < 0x4000))
	{
		m_assembler.Ldr(valueReg, addressReg, scaledIndex);
	}
	else
	{
		auto indexReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Ldr(valueReg, addressReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), (scale == 4));
	}

	CommitSymbolRegister(dst, valueReg);
}

//Guest memory access through a page table of 4 KB pages. The fast path is inline; an address whose page
//isn't in the table goes to the proxy, with the relatives held in registers stored before the call and
//reloaded after it (the proxy can read or change them).
void CCodeGen_AArch64::Emit_PageAccess(const STATEMENT& statement)
{
	Emit_PageAccessImpl(statement, false);
}

void CCodeGen_AArch64::Emit_PageAccessImpl(const STATEMENT& statement, bool signExtToRel64)
{
	bool isLoad = false;
	uint32 size = 4;
	switch(statement.op)
	{
	case OP_LOADFROMPAGE:
		isLoad = true;
		break;
	case OP_LOAD8FROMPAGE:
		isLoad = true;
		size = 1;
		break;
	case OP_LOAD16FROMPAGE:
		isLoad = true;
		size = 2;
		break;
	case OP_STOREATPAGE:
		break;
	case OP_STORE8ATPAGE:
		size = 1;
		break;
	case OP_STORE16ATPAGE:
		size = 2;
		break;
	default:
		assert(false);
		break;
	}

	auto src1 = statement.src1->GetSymbol().get();
	auto src3 = statement.src3->GetSymbol().get();
	CSymbol* dst = isLoad ? statement.dst->GetSymbol().get() : nullptr;

	bool hasDirectRam = (statement.pageLookupOffset != 0);
	auto addressReg = m_precomputedPageAddrValid ? m_precomputedPageAddrReg : PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	m_precomputedPageAddrValid = false;
	auto tableReg = (hasDirectRam && m_fixedFrameRamBasePinned)
	                    ? CAArch64Assembler::x28
	                    : PrepareSymbolRegisterUseRef(src3, GetNextTempRegister64());
	auto valueReg = isLoad ? PrepareSymbolRegisterDef(dst, GetNextTempRegister())
	                       : PrepareSymbolRegisterUse(statement.src2->GetSymbol().get(), GetNextTempRegister());
	auto indexReg = GetNextTempRegister();
	auto pageReg = GetNextTempRegister64();
	auto offsetReg = GetNextTempRegister();
	auto offsetReg64 = static_cast<CAArch64Assembler::REGISTER64>(offsetReg);

	auto coldLabel = m_assembler.CreateLabel();
	auto doneLabel = m_assembler.CreateLabel();

	auto emitMemOp = [&](CAArch64Assembler::REGISTER64 baseReg, CAArch64Assembler::REGISTER64 idxReg64, bool uxtw) {
		switch(statement.op)
		{
		case OP_LOADFROMPAGE:
			m_assembler.Ldr(valueReg, baseReg, idxReg64, false, uxtw);
			break;
		case OP_LOAD8FROMPAGE:
			m_assembler.Ldrb(valueReg, baseReg, idxReg64, false, uxtw);
			break;
		case OP_LOAD16FROMPAGE:
			m_assembler.Ldrh(valueReg, baseReg, idxReg64, false, uxtw);
			break;
		case OP_STOREATPAGE:
			m_assembler.Str(valueReg, baseReg, idxReg64, false, uxtw);
			break;
		case OP_STORE8ATPAGE:
			m_assembler.Strb(valueReg, baseReg, idxReg64, false, uxtw);
			break;
		case OP_STORE16ATPAGE:
			m_assembler.Strh(valueReg, baseReg, idxReg64, false, uxtw);
			break;
		default:
			break;
		}
	};

	if(hasDirectRam)
	{
		//Direct 32 MiB EE RAM fast path: tableReg holds m_ramBase (pinned in x28).
		//Bits 31..25 are guaranteed 0 after cbnz, and MIPS word/half accesses are architecturally aligned,
		//so UXTW register-indexed load/store issues directly in parallel with the bounds check.
		m_assembler.Lsr(indexReg, addressReg, 25);
		m_assembler.Cbnz(indexReg, coldLabel);
		emitMemOp(tableReg, static_cast<CAArch64Assembler::REGISTER64>(addressReg), true);
	}
	else
	{
		m_assembler.Lsr(indexReg, addressReg, 12);
		m_assembler.Ldr(pageReg, tableReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), true);
		m_assembler.Cbz(pageReg, coldLabel);
		//Offset in the page, aligned on the access size (0xFFC, 0xFFE or 0xFFF)
		switch(size)
		{
		case 4:
			m_assembler.And(offsetReg, addressReg, 0, 30, 9);
			break;
		case 2:
			m_assembler.And(offsetReg, addressReg, 0, 31, 10);
			break;
		default:
			m_assembler.And(offsetReg, addressReg, 0, 0, 11);
			break;
		}
		emitMemOp(pageReg, offsetReg64, false);
	}

	m_assembler.MarkLabel(doneLabel);
	if(isLoad)
	{
		if(signExtToRel64)
		{
			auto ext64 = static_cast<CAArch64Assembler::REGISTER64>(valueReg);
			m_assembler.Sxtw(ext64, valueReg);
			m_assembler.Str(ext64, g_baseRegister, dst->m_valueLow);
		}
		else
		{
			CommitSymbolRegister(dst, valueReg);
		}
	}

	COLD_PAGE_STUB stub;
	stub.kind = COLD_PAGE_STUB::KIND_32;
	stub.statement = &statement;
	stub.coldLabel = coldLabel;
	stub.doneLabel = doneLabel;
	stub.addressReg = addressReg;
	stub.indexReg = indexReg;
	stub.pageReg = pageReg;
	stub.offsetReg = offsetReg;
	stub.valueReg32 = valueReg;
	stub.size = size;
	stub.isLoad = isLoad;
	stub.hasDirectRam = hasDirectRam;
	m_coldPageStubs.push_back(stub);
}

uint32 CCodeGen_AArch64::EmitPageAccessSyncBefore(const STATEMENT& statement, uint32 extraStackBytes)
{
	static const std::vector<STATEMENT::PAGE_ACCESS_SYNC> noSync;
	const auto& sync = statement.pageAccessSync ? *statement.pageAccessSync : noSync;

	auto isRelative = [](const CSymbol* symbol) {
		return (symbol->m_type == SYM_RELATIVE) || (symbol->m_type == SYM_REL_REFERENCE) ||
		       (symbol->m_type == SYM_FP_RELATIVE32) || (symbol->m_type == SYM_RELATIVE128);
	};
	auto isMdTemporary = [](const CSymbol* symbol) {
		return (symbol->m_type == SYM_FP_TEMPORARY32) || (symbol->m_type == SYM_TEMPORARY128);
	};
	auto isCallerSavedGpTemp = [](const STATEMENT::PAGE_ACCESS_SYNC& entry) {
		auto symType = entry.symbol->m_type;
		return ((symType == SYM_TEMPORARY) || (symType == SYM_TMP_REFERENCE)) &&
		       (entry.reg->m_valueLow >= MAX_CALLEE_SAVED_REGISTERS);
	};

	for(const auto& entry : sync)
	{
		if(!entry.store || !isRelative(entry.symbol.get())) continue;
		auto reg = entry.reg.get();
		switch(reg->m_type)
		{
		case SYM_REGISTER:
			StoreRegisterInMemory(entry.symbol.get(), g_registers[reg->m_valueLow]);
			break;
		case SYM_REG_REFERENCE:
			assert(false);
			break;
		case SYM_FP_REGISTER32:
			StoreRegisterInMemoryFp32(entry.symbol.get(), g_registersMd[reg->m_valueLow]);
			break;
		case SYM_REGISTER128:
			StoreRegisterInMemory128(entry.symbol.get(), g_registersMd[reg->m_valueLow]);
			break;
		default:
			assert(false);
			break;
		}
	}

	uint32 mdSaveCount = 0;
	uint32 gpSaveCount = 0;
	for(const auto& entry : sync)
	{
		if(isMdTemporary(entry.symbol.get())) mdSaveCount++;
		else if(isCallerSavedGpTemp(entry)) gpSaveCount++;
	}
	uint32 gpStackBytes = ((gpSaveCount * 8) + 15) & ~15U;
	uint32 totalStack = extraStackBytes + (mdSaveCount * 0x10) + gpStackBytes;
	if(totalStack != 0)
	{
		m_assembler.Sub(CAArch64Assembler::xSP, CAArch64Assembler::xSP, static_cast<uint16>(totalStack), CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
		uint32 mdSlot = 0;
		uint32 gpSlot = 0;
		for(const auto& entry : sync)
		{
			if(isMdTemporary(entry.symbol.get()))
			{
				m_assembler.Str_1q(g_registersMd[entry.reg->m_valueLow], CAArch64Assembler::xSP, extraStackBytes + (mdSlot * 0x10));
				mdSlot++;
			}
			else if(isCallerSavedGpTemp(entry))
			{
				auto reg64 = static_cast<CAArch64Assembler::REGISTER64>(g_registers[entry.reg->m_valueLow]);
				m_assembler.Str(reg64, CAArch64Assembler::xSP, extraStackBytes + (mdSaveCount * 0x10) + (gpSlot * 8));
				gpSlot++;
			}
		}
	}
	return totalStack;
}

void CCodeGen_AArch64::EmitPageAccessSyncAfter(const STATEMENT& statement, uint32 extraStackBytes, uint32 totalStack)
{
	static const std::vector<STATEMENT::PAGE_ACCESS_SYNC> noSync;
	const auto& sync = statement.pageAccessSync ? *statement.pageAccessSync : noSync;

	auto isRelative = [](const CSymbol* symbol) {
		return (symbol->m_type == SYM_RELATIVE) || (symbol->m_type == SYM_REL_REFERENCE) ||
		       (symbol->m_type == SYM_FP_RELATIVE32) || (symbol->m_type == SYM_RELATIVE128);
	};
	auto isMdTemporary = [](const CSymbol* symbol) {
		return (symbol->m_type == SYM_FP_TEMPORARY32) || (symbol->m_type == SYM_TEMPORARY128);
	};
	auto isCallerSavedGpTemp = [](const STATEMENT::PAGE_ACCESS_SYNC& entry) {
		auto symType = entry.symbol->m_type;
		return ((symType == SYM_TEMPORARY) || (symType == SYM_TMP_REFERENCE)) &&
		       (entry.reg->m_valueLow >= MAX_CALLEE_SAVED_REGISTERS);
	};

	if(totalStack != 0)
	{
		uint32 mdSaveCount = 0;
		for(const auto& entry : sync)
		{
			if(isMdTemporary(entry.symbol.get())) mdSaveCount++;
		}
		uint32 mdSlot = 0;
		uint32 gpSlot = 0;
		for(const auto& entry : sync)
		{
			if(isMdTemporary(entry.symbol.get()))
			{
				m_assembler.Ldr_1q(g_registersMd[entry.reg->m_valueLow], CAArch64Assembler::xSP, extraStackBytes + (mdSlot * 0x10));
				mdSlot++;
			}
			else if(isCallerSavedGpTemp(entry))
			{
				auto reg64 = static_cast<CAArch64Assembler::REGISTER64>(g_registers[entry.reg->m_valueLow]);
				m_assembler.Ldr(reg64, CAArch64Assembler::xSP, extraStackBytes + (mdSaveCount * 0x10) + (gpSlot * 8));
				gpSlot++;
			}
		}
		m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, static_cast<uint16>(totalStack), CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	}

	for(const auto& entry : sync)
	{
		if(!isRelative(entry.symbol.get())) continue;
		auto reg = entry.reg.get();
		switch(reg->m_type)
		{
		case SYM_REGISTER:
			LoadMemoryInRegister(g_registers[reg->m_valueLow], entry.symbol.get());
			break;
		case SYM_REG_REFERENCE:
			LoadMemoryReferenceInRegister(static_cast<CAArch64Assembler::REGISTER64>(g_registers[reg->m_valueLow]), entry.symbol.get());
			break;
		case SYM_FP_REGISTER32:
			LoadMemoryFp32InRegister(g_registersMd[reg->m_valueLow], entry.symbol.get());
			break;
		case SYM_REGISTER128:
			LoadMemory128InRegister(g_registersMd[reg->m_valueLow], entry.symbol.get());
			break;
		default:
			assert(false);
			break;
		}
	}
}

void CCodeGen_AArch64::EmitPageAccessSlowPath(const STATEMENT& statement, CAArch64Assembler::REGISTER32 addressReg,
                                              CAArch64Assembler::REGISTER32 valueReg, bool isLoad)
{
	//Stage arguments on stack before sync so caller-saved allocated regs (w0..w7) cannot be clobbered.
	//Getters take (context, address), setters (context, value, address)
	auto addrReg64 = static_cast<CAArch64Assembler::REGISTER64>(addressReg);
	auto valReg64 = static_cast<CAArch64Assembler::REGISTER64>(valueReg);
	m_assembler.Stp_PreIdx(addrReg64, valReg64, CAArch64Assembler::xSP, -16);

	uint32 totalStack = EmitPageAccessSyncBefore(statement, 0);

	if(isLoad)
	{
		m_assembler.Ldr(CAArch64Assembler::w1, CAArch64Assembler::xSP, totalStack);
	}
	else
	{
		m_assembler.Ldr(CAArch64Assembler::w2, CAArch64Assembler::xSP, totalStack);
		m_assembler.Ldr(CAArch64Assembler::w1, CAArch64Assembler::xSP, totalStack + 8);
	}
	m_assembler.Mov(CAArch64Assembler::x0, g_baseRegister);
	LoadRelocatablePointer64(CAArch64Assembler::x16, statement.pageAccessProxy);
	m_assembler.Blr(CAArch64Assembler::x16);

	if(isLoad)
	{
		m_assembler.Str(CAArch64Assembler::w0, CAArch64Assembler::xSP, totalStack + 8);
	}

	EmitPageAccessSyncAfter(statement, 0, totalStack);

	if(isLoad)
	{
		m_assembler.Ldr(valueReg, CAArch64Assembler::xSP, 8);
	}
	m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, 16, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
}

void CCodeGen_AArch64::Emit_PageAccess64(const STATEMENT& statement)
{
	bool isLoad = (statement.op == OP_LOAD64FROMPAGE);
	Emit_PageAccess64Impl(statement, isLoad ? statement.dst->GetSymbol().get() : nullptr);
}

void CCodeGen_AArch64::Emit_PageAccess64Impl(const STATEMENT& statement, CSymbol* dst)
{
	bool isLoad = (statement.op == OP_LOAD64FROMPAGE);
	auto src1 = statement.src1->GetSymbol().get();
	auto src3 = statement.src3->GetSymbol().get();

	bool hasDirectRam = (statement.pageLookupOffset != 0);
	auto addressReg = m_precomputedPageAddrValid ? m_precomputedPageAddrReg : PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	m_precomputedPageAddrValid = false;
	auto tableReg = (hasDirectRam && m_fixedFrameRamBasePinned)
	                    ? CAArch64Assembler::x28
	                    : PrepareSymbolRegisterUseRef(src3, GetNextTempRegister64());
	auto valueReg64 = GetNextTempRegister64();
	if(!isLoad)
	{
		LoadSymbol64InRegister(valueReg64, statement.src2->GetSymbol().get());
	}
	auto indexReg = GetNextTempRegister();
	auto pageReg = GetNextTempRegister64();
	auto offsetReg = GetNextTempRegister();
	auto offsetReg64 = static_cast<CAArch64Assembler::REGISTER64>(offsetReg);

	auto coldLabel = m_assembler.CreateLabel();
	auto doneLabel = m_assembler.CreateLabel();

	if(hasDirectRam)
	{
		m_assembler.Lsr(indexReg, addressReg, 25);
		m_assembler.Cbnz(indexReg, coldLabel);
		auto addrReg64 = static_cast<CAArch64Assembler::REGISTER64>(addressReg);
		if(isLoad)
		{
			m_assembler.Ldr(valueReg64, tableReg, addrReg64, false, true);
		}
		else
		{
			m_assembler.Str(valueReg64, tableReg, addrReg64, false, true);
		}
	}
	else
	{
		m_assembler.Lsr(indexReg, addressReg, 12);
		m_assembler.Ldr(pageReg, tableReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), true);
		m_assembler.Cbz(pageReg, coldLabel);
		//Offset in the page, 8-byte aligned (0xFF8)
		m_assembler.And(offsetReg, addressReg, 0, 29, 8);
		if(isLoad)
		{
			m_assembler.Ldr(valueReg64, pageReg, offsetReg64, false);
		}
		else
		{
			m_assembler.Str(valueReg64, pageReg, offsetReg64, false);
		}
	}

	m_assembler.MarkLabel(doneLabel);
	if(isLoad)
	{
		StoreRegisterInMemory64(dst, valueReg64);
	}

	COLD_PAGE_STUB stub;
	stub.kind = COLD_PAGE_STUB::KIND_64;
	stub.statement = &statement;
	stub.coldLabel = coldLabel;
	stub.doneLabel = doneLabel;
	stub.addressReg = addressReg;
	stub.indexReg = indexReg;
	stub.pageReg = pageReg;
	stub.offsetReg = offsetReg;
	stub.valueReg64 = valueReg64;
	stub.size = 8;
	stub.isLoad = isLoad;
	stub.hasDirectRam = hasDirectRam;
	m_coldPageStubs.push_back(stub);
}

void CCodeGen_AArch64::Emit_PageAccess128(const STATEMENT& statement)
{
	bool isLoad = (statement.op == OP_MD_LOADFROMPAGE);
	auto src1 = statement.src1->GetSymbol().get();
	auto src3 = statement.src3->GetSymbol().get();
	CSymbol* dst = isLoad ? statement.dst->GetSymbol().get() : nullptr;

	bool hasDirectRam = (statement.pageLookupOffset != 0);
	auto addressReg = m_precomputedPageAddrValid ? m_precomputedPageAddrReg : PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	m_precomputedPageAddrValid = false;
	auto tableReg = (hasDirectRam && m_fixedFrameRamBasePinned)
	                    ? CAArch64Assembler::x28
	                    : PrepareSymbolRegisterUseRef(src3, GetNextTempRegister64());
	auto valueRegMd = isLoad ? PrepareSymbolRegisterDefMd(dst)
	                         : PrepareSymbolRegisterUseMd(statement.src2->GetSymbol().get());
	auto indexReg = GetNextTempRegister();
	auto pageReg = GetNextTempRegister64();
	auto offsetReg = GetNextTempRegister();
	auto offsetReg64 = static_cast<CAArch64Assembler::REGISTER64>(offsetReg);

	auto coldLabel = m_assembler.CreateLabel();
	auto doneLabel = m_assembler.CreateLabel();

	if(hasDirectRam)
	{
		m_assembler.Lsr(indexReg, addressReg, 25);
		m_assembler.Cbnz(indexReg, coldLabel);
		//Offset in 32 MiB RAM, 16-byte aligned (0x01FFFFF0)
		m_assembler.And(offsetReg, addressReg, 0, 28, 20);
		if(isLoad)
		{
			m_assembler.Ldr_1q(valueRegMd, tableReg, offsetReg64, false);
		}
		else
		{
			m_assembler.Str_1q(valueRegMd, tableReg, offsetReg64, false);
		}
	}
	else
	{
		m_assembler.Lsr(indexReg, addressReg, 12);
		m_assembler.Ldr(pageReg, tableReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), true);
		m_assembler.Cbz(pageReg, coldLabel);
		//Offset in the page, 16-byte aligned (0xFF0)
		m_assembler.And(offsetReg, addressReg, 0, 28, 7);
		if(isLoad)
		{
			m_assembler.Ldr_1q(valueRegMd, pageReg, offsetReg64, false);
		}
		else
		{
			m_assembler.Str_1q(valueRegMd, pageReg, offsetReg64, false);
		}
	}

	m_assembler.MarkLabel(doneLabel);
	if(isLoad)
	{
		CommitSymbolRegisterMd(dst, valueRegMd);
	}

	COLD_PAGE_STUB stub;
	stub.kind = COLD_PAGE_STUB::KIND_128;
	stub.statement = &statement;
	stub.coldLabel = coldLabel;
	stub.doneLabel = doneLabel;
	stub.addressReg = addressReg;
	stub.indexReg = indexReg;
	stub.pageReg = pageReg;
	stub.offsetReg = offsetReg;
	stub.valueRegMd = valueRegMd;
	stub.size = 16;
	stub.isLoad = isLoad;
	stub.hasDirectRam = hasDirectRam;
	m_coldPageStubs.push_back(stub);
}

void CCodeGen_AArch64::Emit_PageAccessFp32(const STATEMENT& statement)
{
	bool isLoad = (statement.op == OP_FP_LOADFROMPAGE);
	auto src1 = statement.src1->GetSymbol().get();
	auto src3 = statement.src3->GetSymbol().get();
	CSymbol* dst = isLoad ? statement.dst->GetSymbol().get() : nullptr;

	bool hasDirectRam = (statement.pageLookupOffset != 0);
	auto addressReg = m_precomputedPageAddrValid ? m_precomputedPageAddrReg : PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	m_precomputedPageAddrValid = false;
	auto tableReg = (hasDirectRam && m_fixedFrameRamBasePinned)
	                    ? CAArch64Assembler::x28
	                    : PrepareSymbolRegisterUseRef(src3, GetNextTempRegister64());
	auto valueRegFp = isLoad ? PrepareSymbolRegisterDefFp(dst)
	                         : PrepareSymbolRegisterUseFp(statement.src2->GetSymbol().get());
	auto indexReg = GetNextTempRegister();
	auto pageReg = GetNextTempRegister64();
	auto offsetReg = GetNextTempRegister();
	auto offsetReg64 = static_cast<CAArch64Assembler::REGISTER64>(offsetReg);

	auto coldLabel = m_assembler.CreateLabel();
	auto doneLabel = m_assembler.CreateLabel();

	if(hasDirectRam)
	{
		m_assembler.Lsr(indexReg, addressReg, 25);
		m_assembler.Cbnz(indexReg, coldLabel);
		if(isLoad)
		{
			m_assembler.Ldr_1s_Uxtw(valueRegFp, tableReg, addressReg);
		}
		else
		{
			m_assembler.Str_1s_Uxtw(valueRegFp, tableReg, addressReg);
		}
	}
	else
	{
		m_assembler.Lsr(indexReg, addressReg, 12);
		m_assembler.Ldr(pageReg, tableReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), true);
		m_assembler.Cbz(pageReg, coldLabel);
		//Offset in 4 KiB page, 4-byte aligned (0xFFC)
		m_assembler.And(offsetReg, addressReg, 0, 30, 9);
		if(isLoad)
		{
			m_assembler.Ldr_1s_Uxtw(valueRegFp, pageReg, offsetReg);
		}
		else
		{
			m_assembler.Str_1s_Uxtw(valueRegFp, pageReg, offsetReg);
		}
	}

	m_assembler.MarkLabel(doneLabel);
	if(isLoad)
	{
		CommitSymbolRegisterFp(dst, valueRegFp);
	}

	COLD_PAGE_STUB stub;
	stub.kind = COLD_PAGE_STUB::KIND_FP32;
	stub.statement = &statement;
	stub.coldLabel = coldLabel;
	stub.doneLabel = doneLabel;
	stub.addressReg = addressReg;
	stub.indexReg = indexReg;
	stub.pageReg = pageReg;
	stub.offsetReg = offsetReg;
	stub.valueRegMd = valueRegFp;
	stub.size = 4;
	stub.isLoad = isLoad;
	stub.hasDirectRam = hasDirectRam;
	m_coldPageStubs.push_back(stub);
}

void CCodeGen_AArch64::EnsureVerifiedBasePtr(uint32 slot, uint32 regIdx)
{
	static constexpr CAArch64Assembler::REGISTER64 kVerifiedBaseRegs[2] = {
		CAArch64Assembler::x8, CAArch64Assembler::x17
	};
	auto hostReg = kVerifiedBaseRegs[slot];
	auto baseReg = g_registers[regIdx];
	auto tmp = GetNextTempRegister();
	//hostReg = (baseReg < 0x01FFE000) ? (x28 + uxtw(baseReg)) : 0.
	//Any aligned offset 0 <= imm <= 0x0FF8 is guaranteed < 0x02000000 (32 MiB EE RAM) without 32-bit wrap.
	m_assembler.Lsr(tmp, baseReg, 13);
	m_assembler.Cmp(tmp, 0x0FFF, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	m_assembler.Add_Uxtw(hostReg, CAArch64Assembler::x28, baseReg);
	m_assembler.Csel(hostReg, hostReg, CAArch64Assembler::xZR, CAArch64Assembler::CONDITION_CC);
	m_verifiedBaseRegIdx[slot] = static_cast<int>(regIdx);
	m_blockUsedVerifiedBase = true;
}

void CCodeGen_AArch64::Emit_PageAccessBaseImm(const STATEMENT& statement, CAArch64Assembler::REGISTER32 baseReg, uint32 imm, CAArch64Assembler::REGISTER64 hostBaseReg, CSymbol* dstOverride, bool signExtToRel64)
{
	auto coldLabel = m_assembler.CreateLabel();
	auto doneLabel = m_assembler.CreateLabel();
	auto addressReg = GetNextTempRegister();
	auto indexReg = GetNextTempRegister();
	auto pageReg = GetNextTempRegister64();
	auto offsetReg = GetNextTempRegister();

	COLD_PAGE_STUB stub;
	stub.statement = &statement;
	stub.coldLabel = coldLabel;
	stub.doneLabel = doneLabel;
	stub.addressReg = addressReg;
	stub.indexReg = indexReg;
	stub.pageReg = pageReg;
	stub.offsetReg = offsetReg;
	stub.hasDirectRam = true;
	stub.useBaseImm = true;
	stub.baseReg = baseReg;
	stub.baseImm = imm;

	if(statement.op == OP_LOAD64FROMPAGE || statement.op == OP_STORE64ATPAGE)
	{
		bool isLoad = (statement.op == OP_LOAD64FROMPAGE);
		CSymbol* dst = isLoad ? (dstOverride ? dstOverride : statement.dst->GetSymbol().get()) : nullptr;
		auto valueReg64 = GetNextTempRegister64();
		if(!isLoad)
		{
			LoadSymbol64InRegister(valueReg64, statement.src2->GetSymbol().get());
		}
		m_assembler.Cbz(hostBaseReg, coldLabel);
		if(isLoad)
		{
			m_assembler.Ldr(valueReg64, hostBaseReg, imm);
		}
		else
		{
			m_assembler.Str(valueReg64, hostBaseReg, imm);
		}
		m_assembler.MarkLabel(doneLabel);
		if(isLoad)
		{
			StoreRegisterInMemory64(dst, valueReg64);
		}
		stub.kind = COLD_PAGE_STUB::KIND_64;
		stub.valueReg64 = valueReg64;
		stub.size = 8;
		stub.isLoad = isLoad;
	}
	else if(statement.op == OP_FP_LOADFROMPAGE || statement.op == OP_FP_STOREATPAGE)
	{
		bool isLoad = (statement.op == OP_FP_LOADFROMPAGE);
		CSymbol* dst = isLoad ? statement.dst->GetSymbol().get() : nullptr;
		auto valueRegFp = isLoad ? PrepareSymbolRegisterDefFp(dst)
		                         : PrepareSymbolRegisterUseFp(statement.src2->GetSymbol().get());
		m_assembler.Cbz(hostBaseReg, coldLabel);
		if(isLoad)
		{
			m_assembler.Ldr_1s(valueRegFp, hostBaseReg, imm);
		}
		else
		{
			m_assembler.Str_1s(valueRegFp, hostBaseReg, imm);
		}
		m_assembler.MarkLabel(doneLabel);
		if(isLoad)
		{
			CommitSymbolRegisterFp(dst, valueRegFp);
		}
		stub.kind = COLD_PAGE_STUB::KIND_FP32;
		stub.valueRegMd = valueRegFp;
		stub.size = 4;
		stub.isLoad = isLoad;
	}
	else if(statement.op == OP_MD_LOADFROMPAGE || statement.op == OP_MD_STOREATPAGE)
	{
		bool isLoad = (statement.op == OP_MD_LOADFROMPAGE);
		CSymbol* dst = isLoad ? statement.dst->GetSymbol().get() : nullptr;
		auto valueRegMd = isLoad ? PrepareSymbolRegisterDefMd(dst)
		                         : PrepareSymbolRegisterUseMd(statement.src2->GetSymbol().get());
		m_assembler.Cbz(hostBaseReg, coldLabel);
		//PS2 128-bit LQ/SQ/LQC2/SQC2 masks the low 4 address bits; m_ram is 64-byte aligned and imm is 16-byte aligned.
		m_assembler.And(pageReg, hostBaseReg, 1, 60, 59);
		if(isLoad)
		{
			m_assembler.Ldr_1q(valueRegMd, pageReg, imm);
		}
		else
		{
			m_assembler.Str_1q(valueRegMd, pageReg, imm);
		}
		m_assembler.MarkLabel(doneLabel);
		if(isLoad)
		{
			CommitSymbolRegisterMd(dst, valueRegMd);
		}
		stub.kind = COLD_PAGE_STUB::KIND_128;
		stub.valueRegMd = valueRegMd;
		stub.size = 16;
		stub.isLoad = isLoad;
	}
	else
	{
		bool isLoad = (statement.op == OP_LOADFROMPAGE || statement.op == OP_LOAD8FROMPAGE || statement.op == OP_LOAD16FROMPAGE);
		uint32 size = (statement.op == OP_LOAD8FROMPAGE || statement.op == OP_STORE8ATPAGE) ? 1
		            : (statement.op == OP_LOAD16FROMPAGE || statement.op == OP_STORE16ATPAGE) ? 2
		            : 4;
		CSymbol* dst = isLoad ? statement.dst->GetSymbol().get() : nullptr;
		auto valueReg = isLoad ? PrepareSymbolRegisterDef(dst, GetNextTempRegister())
		                       : PrepareSymbolRegisterUse(statement.src2->GetSymbol().get(), GetNextTempRegister());
		m_assembler.Cbz(hostBaseReg, coldLabel);
		switch(statement.op)
		{
		case OP_LOADFROMPAGE:
			m_assembler.Ldr(valueReg, hostBaseReg, imm);
			break;
		case OP_LOAD8FROMPAGE:
			m_assembler.Ldrb(valueReg, hostBaseReg, imm);
			break;
		case OP_LOAD16FROMPAGE:
			m_assembler.Ldrh(valueReg, hostBaseReg, imm);
			break;
		case OP_STOREATPAGE:
			m_assembler.Str(valueReg, hostBaseReg, imm);
			break;
		case OP_STORE8ATPAGE:
			m_assembler.Strb(valueReg, hostBaseReg, imm);
			break;
		case OP_STORE16ATPAGE:
			m_assembler.Strh(valueReg, hostBaseReg, imm);
			break;
		default:
			assert(false);
			break;
		}
		m_assembler.MarkLabel(doneLabel);
		if(isLoad)
		{
			if(signExtToRel64)
			{
				auto ext64 = static_cast<CAArch64Assembler::REGISTER64>(valueReg);
				m_assembler.Sxtw(ext64, valueReg);
				m_assembler.Str(ext64, g_baseRegister, dst->m_valueLow);
			}
			else
			{
				CommitSymbolRegister(dst, valueReg);
			}
		}
		stub.kind = COLD_PAGE_STUB::KIND_32;
		stub.valueReg32 = valueReg;
		stub.size = size;
		stub.isLoad = isLoad;
	}

	m_coldPageStubs.push_back(stub);
}

void CCodeGen_AArch64::Emit_PageAccessBaseImmPair(const STATEMENT& stmt1, const STATEMENT& stmt2, CAArch64Assembler::REGISTER32 baseReg, uint32 imm1, CAArch64Assembler::REGISTER64 hostBaseReg)
{
	bool isLoad = (stmt1.op == OP_LOADFROMPAGE);
	auto coldLabel1 = m_assembler.CreateLabel();
	auto coldLabel2 = m_assembler.CreateLabel();
	auto doneLabel = m_assembler.CreateLabel();

	auto coldAddrReg = GetNextTempRegister();
	auto coldIdxReg = GetNextTempRegister();
	auto coldPageReg = GetNextTempRegister64();
	auto coldOffReg = GetNextTempRegister();

	CAArch64Assembler::REGISTER32 valReg1;
	CAArch64Assembler::REGISTER32 valReg2;
	if(isLoad)
	{
		valReg1 = g_registers[stmt1.dst->GetSymbol()->m_valueLow];
		valReg2 = g_registers[stmt2.dst->GetSymbol()->m_valueLow];
		assert(valReg1 != valReg2);
	}
	else
	{
		valReg1 = PrepareSymbolRegisterUse(stmt1.src2->GetSymbol().get(), GetNextTempRegister());
		valReg2 = g_registers[stmt2.src2->GetSymbol()->m_valueLow];
	}

	m_assembler.Cbz(hostBaseReg, coldLabel1);
	if(isLoad)
	{
		m_assembler.Ldp(valReg1, valReg2, hostBaseReg, static_cast<int32>(imm1));
	}
	else
	{
		m_assembler.Stp(valReg1, valReg2, hostBaseReg, static_cast<int32>(imm1));
	}
	m_assembler.MarkLabel(doneLabel);

	COLD_PAGE_STUB stub1;
	stub1.kind = COLD_PAGE_STUB::KIND_32;
	stub1.statement = &stmt1;
	stub1.coldLabel = coldLabel1;
	stub1.doneLabel = coldLabel2;
	stub1.addressReg = coldAddrReg;
	stub1.indexReg = coldIdxReg;
	stub1.pageReg = coldPageReg;
	stub1.offsetReg = coldOffReg;
	stub1.valueReg32 = valReg1;
	stub1.size = 4;
	stub1.isLoad = isLoad;
	stub1.hasDirectRam = true;
	stub1.useBaseImm = true;
	stub1.baseReg = baseReg;
	stub1.baseImm = imm1;

	COLD_PAGE_STUB stub2;
	stub2.kind = COLD_PAGE_STUB::KIND_32;
	stub2.statement = &stmt2;
	stub2.coldLabel = coldLabel2;
	stub2.doneLabel = doneLabel;
	stub2.addressReg = coldAddrReg;
	stub2.indexReg = coldIdxReg;
	stub2.pageReg = coldPageReg;
	stub2.offsetReg = coldOffReg;
	stub2.valueReg32 = valReg2;
	stub2.size = 4;
	stub2.isLoad = isLoad;
	stub2.hasDirectRam = true;
	stub2.useBaseImm = true;
	stub2.baseReg = baseReg;
	stub2.baseImm = imm1 + 4U;

	m_coldPageStubs.push_back(stub1);
	m_coldPageStubs.push_back(stub2);
}

void CCodeGen_AArch64::EmitColdPageStubs()
{
	for(const auto& stub : m_coldPageStubs)
	{
		const auto& statement = *stub.statement;
		auto offsetReg64 = static_cast<CAArch64Assembler::REGISTER64>(stub.offsetReg);

		m_assembler.MarkLabel(stub.coldLabel);
		if(stub.useBaseImm)
		{
			if(stub.baseImm == 0)
			{
				m_assembler.Mov(stub.addressReg, stub.baseReg);
			}
			else
			{
				m_assembler.Add(stub.addressReg, stub.baseReg, static_cast<uint16>(stub.baseImm), CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
			}
		}
		if(stub.kind == COLD_PAGE_STUB::KIND_32)
		{
			if(stub.hasDirectRam)
			{
				auto slowLabel = m_assembler.CreateLabel();
				m_assembler.Ldr(stub.pageReg, g_baseRegister, statement.pageLookupOffset);
				m_assembler.Lsr(stub.indexReg, stub.addressReg, 12);
				m_assembler.Ldr(stub.pageReg, stub.pageReg, static_cast<CAArch64Assembler::REGISTER64>(stub.indexReg), true);
				m_assembler.Cbz(stub.pageReg, slowLabel);
				switch(stub.size)
				{
				case 4:
					m_assembler.And(stub.offsetReg, stub.addressReg, 0, 30, 9);
					break;
				case 2:
					m_assembler.And(stub.offsetReg, stub.addressReg, 0, 31, 10);
					break;
				default:
					m_assembler.And(stub.offsetReg, stub.addressReg, 0, 0, 11);
					break;
				}
				switch(statement.op)
				{
				case OP_LOADFROMPAGE:
					m_assembler.Ldr(stub.valueReg32, stub.pageReg, offsetReg64, false);
					break;
				case OP_LOAD8FROMPAGE:
					m_assembler.Ldrb(stub.valueReg32, stub.pageReg, offsetReg64, false);
					break;
				case OP_LOAD16FROMPAGE:
					m_assembler.Ldrh(stub.valueReg32, stub.pageReg, offsetReg64, false);
					break;
				case OP_STOREATPAGE:
					m_assembler.Str(stub.valueReg32, stub.pageReg, offsetReg64, false);
					break;
				case OP_STORE8ATPAGE:
					m_assembler.Strb(stub.valueReg32, stub.pageReg, offsetReg64, false);
					break;
				case OP_STORE16ATPAGE:
					m_assembler.Strh(stub.valueReg32, stub.pageReg, offsetReg64, false);
					break;
				default:
					break;
				}
				m_assembler.B(stub.doneLabel);
				m_assembler.MarkLabel(slowLabel);
			}
			if(m_blockUsedVerifiedBase)
			{
				m_assembler.Stp_PreIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, -16);
			}
			EmitPageAccessSlowPath(statement, stub.addressReg, stub.valueReg32, stub.isLoad);
			if(m_blockUsedVerifiedBase)
			{
				m_assembler.Ldp_PostIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, 16);
			}
			m_assembler.B(stub.doneLabel);
		}
		else if(stub.kind == COLD_PAGE_STUB::KIND_64)
		{
			if(stub.hasDirectRam)
			{
				auto slowLabel = m_assembler.CreateLabel();
				m_assembler.Ldr(stub.pageReg, g_baseRegister, statement.pageLookupOffset);
				m_assembler.Lsr(stub.indexReg, stub.addressReg, 12);
				m_assembler.Ldr(stub.pageReg, stub.pageReg, static_cast<CAArch64Assembler::REGISTER64>(stub.indexReg), true);
				m_assembler.Cbz(stub.pageReg, slowLabel);
				m_assembler.And(stub.offsetReg, stub.addressReg, 0, 29, 8);
				if(stub.isLoad)
				{
					m_assembler.Ldr(stub.valueReg64, stub.pageReg, offsetReg64, false);
				}
				else
				{
					m_assembler.Str(stub.valueReg64, stub.pageReg, offsetReg64, false);
				}
				m_assembler.B(stub.doneLabel);
				m_assembler.MarkLabel(slowLabel);
			}
			auto addrReg64 = static_cast<CAArch64Assembler::REGISTER64>(stub.addressReg);
			if(m_blockUsedVerifiedBase)
			{
				m_assembler.Stp_PreIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, -16);
			}
			m_assembler.Stp_PreIdx(addrReg64, stub.valueReg64, CAArch64Assembler::xSP, -16);
			uint32 totalStack = EmitPageAccessSyncBefore(statement, 0);
			if(stub.isLoad)
			{
				m_assembler.Ldr(CAArch64Assembler::w1, CAArch64Assembler::xSP, totalStack);
			}
			else
			{
				m_assembler.Ldr(CAArch64Assembler::w2, CAArch64Assembler::xSP, totalStack);
				m_assembler.Ldr(CAArch64Assembler::x1, CAArch64Assembler::xSP, totalStack + 8);
			}
			m_assembler.Mov(CAArch64Assembler::x0, g_baseRegister);
			LoadRelocatablePointer64(CAArch64Assembler::x16, statement.pageAccessProxy);
			m_assembler.Blr(CAArch64Assembler::x16);
			if(stub.isLoad)
			{
				m_assembler.Str(CAArch64Assembler::x0, CAArch64Assembler::xSP, totalStack + 8);
			}
			EmitPageAccessSyncAfter(statement, 0, totalStack);
			if(stub.isLoad)
			{
				m_assembler.Ldr(stub.valueReg64, CAArch64Assembler::xSP, 8);
			}
			m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, 16, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
			if(m_blockUsedVerifiedBase)
			{
				m_assembler.Ldp_PostIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, 16);
			}
			m_assembler.B(stub.doneLabel);
		}
		else if(stub.kind == COLD_PAGE_STUB::KIND_128)
		{
			if(stub.hasDirectRam)
			{
				auto slowLabel = m_assembler.CreateLabel();
				m_assembler.Ldr(stub.pageReg, g_baseRegister, statement.pageLookupOffset);
				m_assembler.Lsr(stub.indexReg, stub.addressReg, 12);
				m_assembler.Ldr(stub.pageReg, stub.pageReg, static_cast<CAArch64Assembler::REGISTER64>(stub.indexReg), true);
				m_assembler.Cbz(stub.pageReg, slowLabel);
				m_assembler.And(stub.offsetReg, stub.addressReg, 0, 28, 7);
				m_assembler.Add(stub.pageReg, stub.pageReg, offsetReg64);
				if(stub.isLoad)
				{
					m_assembler.Ldr_1q(stub.valueRegMd, stub.pageReg, 0);
				}
				else
				{
					m_assembler.Str_1q(stub.valueRegMd, stub.pageReg, 0);
				}
				m_assembler.B(stub.doneLabel);
				m_assembler.MarkLabel(slowLabel);
			}
			auto addrReg64 = static_cast<CAArch64Assembler::REGISTER64>(stub.addressReg);
			if(stub.isLoad)
			{
				if(m_blockUsedVerifiedBase)
				{
					m_assembler.Stp_PreIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, -16);
				}
				m_assembler.Stp_PreIdx(addrReg64, addrReg64, CAArch64Assembler::xSP, -16);
				uint32 totalStack = EmitPageAccessSyncBefore(statement, 0);
				m_assembler.Ldr(CAArch64Assembler::w1, CAArch64Assembler::xSP, totalStack);
				m_assembler.Mov(CAArch64Assembler::x0, g_baseRegister);
				LoadRelocatablePointer64(CAArch64Assembler::x16, statement.pageAccessProxy);
				m_assembler.Blr(CAArch64Assembler::x16);
				m_assembler.Str(CAArch64Assembler::x0, CAArch64Assembler::xSP, totalStack);
				m_assembler.Str(CAArch64Assembler::x1, CAArch64Assembler::xSP, totalStack + 8);
				EmitPageAccessSyncAfter(statement, 0, totalStack);
				m_assembler.Ldr_1q(stub.valueRegMd, CAArch64Assembler::xSP, 0);
				m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, 16, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
				if(m_blockUsedVerifiedBase)
				{
					m_assembler.Ldp_PostIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, 16);
				}
			}
			else
			{
				if(m_blockUsedVerifiedBase)
				{
					m_assembler.Stp_PreIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, -16);
				}
				m_assembler.Stp_PreIdx(addrReg64, addrReg64, CAArch64Assembler::xSP, -16);
				uint32 totalStack = EmitPageAccessSyncBefore(statement, 0x10);
				m_assembler.Str_1q(stub.valueRegMd, CAArch64Assembler::xSP, 0);
				m_assembler.Ldr(CAArch64Assembler::w2, CAArch64Assembler::xSP, totalStack);
				m_assembler.Add(CAArch64Assembler::x1, CAArch64Assembler::xSP, 0, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
				m_assembler.Mov(CAArch64Assembler::x0, g_baseRegister);
				LoadRelocatablePointer64(CAArch64Assembler::x16, statement.pageAccessProxy);
				m_assembler.Blr(CAArch64Assembler::x16);
				EmitPageAccessSyncAfter(statement, 0x10, totalStack);
				m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, 16, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
				if(m_blockUsedVerifiedBase)
				{
					m_assembler.Ldp_PostIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, 16);
				}
			}
			m_assembler.B(stub.doneLabel);
		}
		else
		{
			//KIND_FP32
			if(stub.hasDirectRam)
			{
				auto slowLabel = m_assembler.CreateLabel();
				m_assembler.Ldr(stub.pageReg, g_baseRegister, statement.pageLookupOffset);
				m_assembler.Lsr(stub.indexReg, stub.addressReg, 12);
				m_assembler.Ldr(stub.pageReg, stub.pageReg, static_cast<CAArch64Assembler::REGISTER64>(stub.indexReg), true);
				m_assembler.Cbz(stub.pageReg, slowLabel);
				m_assembler.And(stub.offsetReg, stub.addressReg, 0, 30, 9);
				m_assembler.Add(stub.pageReg, stub.pageReg, offsetReg64);
				if(stub.isLoad)
				{
					m_assembler.Ldr_1s(stub.valueRegMd, stub.pageReg, 0);
				}
				else
				{
					m_assembler.Str_1s(stub.valueRegMd, stub.pageReg, 0);
				}
				m_assembler.B(stub.doneLabel);
				m_assembler.MarkLabel(slowLabel);
			}
			auto addrReg64 = static_cast<CAArch64Assembler::REGISTER64>(stub.addressReg);
			if(stub.isLoad)
			{
				if(m_blockUsedVerifiedBase)
				{
					m_assembler.Stp_PreIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, -16);
				}
				m_assembler.Stp_PreIdx(addrReg64, addrReg64, CAArch64Assembler::xSP, -16);
				uint32 totalStack = EmitPageAccessSyncBefore(statement, 0);
				m_assembler.Ldr(CAArch64Assembler::w1, CAArch64Assembler::xSP, totalStack);
				m_assembler.Mov(CAArch64Assembler::x0, g_baseRegister);
				LoadRelocatablePointer64(CAArch64Assembler::x16, statement.pageAccessProxy);
				m_assembler.Blr(CAArch64Assembler::x16);
				m_assembler.Str(CAArch64Assembler::w0, CAArch64Assembler::xSP, totalStack);
				EmitPageAccessSyncAfter(statement, 0, totalStack);
				m_assembler.Ldr_1s(stub.valueRegMd, CAArch64Assembler::xSP, 0);
				m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, 16, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
				if(m_blockUsedVerifiedBase)
				{
					m_assembler.Ldp_PostIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, 16);
				}
			}
			else
			{
				if(m_blockUsedVerifiedBase)
				{
					m_assembler.Stp_PreIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, -16);
				}
				m_assembler.Stp_PreIdx(addrReg64, addrReg64, CAArch64Assembler::xSP, -16);
				m_assembler.Str_1s(stub.valueRegMd, CAArch64Assembler::xSP, 8);
				uint32 totalStack = EmitPageAccessSyncBefore(statement, 0);
				m_assembler.Ldr(CAArch64Assembler::w2, CAArch64Assembler::xSP, totalStack);
				m_assembler.Ldr(CAArch64Assembler::w1, CAArch64Assembler::xSP, totalStack + 8);
				m_assembler.Mov(CAArch64Assembler::x0, g_baseRegister);
				LoadRelocatablePointer64(CAArch64Assembler::x16, statement.pageAccessProxy);
				m_assembler.Blr(CAArch64Assembler::x16);
				EmitPageAccessSyncAfter(statement, 0, totalStack);
				m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, 16, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
				if(m_blockUsedVerifiedBase)
				{
					m_assembler.Ldp_PostIdx(CAArch64Assembler::x8, CAArch64Assembler::x17, CAArch64Assembler::xSP, 16);
				}
			}
			m_assembler.B(stub.doneLabel);
		}
	}
}

void CCodeGen_AArch64::Emit_LoadFromRef_Ref_VarVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDefRef(dst, GetNextTempRegister64());
	auto src1Reg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());

	m_assembler.Ldr(dstReg, src1Reg, 0);

	CommitSymbolRegisterRef(dst, dstReg);
}

void CCodeGen_AArch64::Emit_LoadFromRef_Ref_VarVarAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();
	uint8 scale = static_cast<uint8>(statement.jmpCondition);

	assert(scale == 8);

	auto valueReg = PrepareSymbolRegisterDefRef(dst, GetNextTempRegister64());
	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());

	if(uint32 scaledIndex = (src2->m_valueLow * scale); src2->IsConstant() && (scaledIndex < 0x8000))
	{
		m_assembler.Ldr(valueReg, addressReg, scaledIndex);
	}
	else
	{
		auto indexReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Ldr(valueReg, addressReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), (scale == 8));
	}

	CommitSymbolRegisterRef(dst, valueReg);
}

void CCodeGen_AArch64::Emit_Load8FromRef_MemVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());

	m_assembler.Ldrb(dstReg, addressReg, 0);

	CommitSymbolRegister(dst, dstReg);
}

void CCodeGen_AArch64::Emit_Load8FromRef_MemVarAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();
	uint8 scale = static_cast<uint8>(statement.jmpCondition);

	assert(scale == 1);

	auto valueReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());

	if(uint32 scaledIndex = (src2->m_valueLow * scale); src2->IsConstant() && (scaledIndex < 0x1000))
	{
		m_assembler.Ldrb(valueReg, addressReg, scaledIndex);
	}
	else
	{
		auto indexReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Ldrb(valueReg, addressReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), (scale == 1));
	}

	CommitSymbolRegister(dst, valueReg);
}

void CCodeGen_AArch64::Emit_Load16FromRef_MemVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());

	m_assembler.Ldrh(dstReg, addressReg, 0);

	CommitSymbolRegister(dst, dstReg);
}

void CCodeGen_AArch64::Emit_Load16FromRef_MemVarAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();
	uint8 scale = static_cast<uint8>(statement.jmpCondition);

	assert(scale == 1);

	auto valueReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());

	if(uint32 scaledIndex = (src2->m_valueLow * scale); src2->IsConstant() && (scaledIndex < 0x2000))
	{
		m_assembler.Ldrh(valueReg, addressReg, scaledIndex);
	}
	else
	{
		auto indexReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Ldrh(valueReg, addressReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), false);
	}

	CommitSymbolRegister(dst, valueReg);
}

void CCodeGen_AArch64::Emit_StoreAtRef_VarAny(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto valueReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());

	m_assembler.Str(valueReg, addressReg, 0);
}

void CCodeGen_AArch64::Emit_StoreAtRef_VarAnyAny(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();
	auto src3 = statement.src3->GetSymbol().get();
	uint8 scale = static_cast<uint8>(statement.jmpCondition);

	assert((scale == 1) || (scale == 4));

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto valueReg = PrepareSymbolRegisterUse(src3, GetNextTempRegister());

	if(uint32 scaledIndex = (src2->m_valueLow * scale); src2->IsConstant() && (scaledIndex < 0x4000))
	{
		m_assembler.Str(valueReg, addressReg, scaledIndex);
	}
	else
	{
		auto indexReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Str(valueReg, addressReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), (scale == 4));
	}
}

void CCodeGen_AArch64::Emit_Store8AtRef_VarAny(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto valueReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());

	m_assembler.Strb(valueReg, addressReg, 0);
}

void CCodeGen_AArch64::Emit_Store8AtRef_VarAnyAny(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();
	auto src3 = statement.src3->GetSymbol().get();
	uint8 scale = static_cast<uint8>(statement.jmpCondition);

	assert(scale == 1);

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto valueReg = PrepareSymbolRegisterUse(src3, GetNextTempRegister());

	if(uint32 scaledIndex = (src2->m_valueLow * scale); src2->IsConstant() && (scaledIndex < 0x1000))
	{
		m_assembler.Strb(valueReg, addressReg, scaledIndex);
	}
	else
	{
		auto indexReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Strb(valueReg, addressReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), (scale == 1));
	}
}

void CCodeGen_AArch64::Emit_Store16AtRef_VarAny(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto valueReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());

	m_assembler.Strh(valueReg, addressReg, 0);
}

void CCodeGen_AArch64::Emit_Store16AtRef_VarAnyAny(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();
	auto src3 = statement.src3->GetSymbol().get();
	uint8 scale = static_cast<uint8>(statement.jmpCondition);

	assert(scale == 1);

	auto addressReg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());
	auto valueReg = PrepareSymbolRegisterUse(src3, GetNextTempRegister());

	if(uint32 scaledIndex = (src2->m_valueLow * scale); src2->IsConstant() && (scaledIndex < 0x2000))
	{
		m_assembler.Strh(valueReg, addressReg, scaledIndex);
	}
	else
	{
		auto indexReg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Strh(valueReg, addressReg, static_cast<CAArch64Assembler::REGISTER64>(indexReg), (scale == 2));
	}
}

void CCodeGen_AArch64::Emit_Param_Ctx(const STATEMENT& statement)
{
	FRAMEWORK_MAYBE_UNUSED auto src1 = statement.src1->GetSymbol().get();

	assert(src1->m_type == SYM_CONTEXT);

	m_params.push_back(
	    [this](PARAM_STATE& paramState) {
		    auto paramReg = PrepareParam64(paramState);
		    m_assembler.Mov(paramReg, g_baseRegister);
		    CommitParam64(paramState);
	    });
}

void CCodeGen_AArch64::Emit_Param_Reg(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	assert(src1->m_type == SYM_REGISTER);

	m_params.push_back(
	    [this, src1](PARAM_STATE& paramState) {
		    auto paramReg = PrepareParam(paramState);
		    m_assembler.Mov(paramReg, g_registers[src1->m_valueLow]);
		    CommitParam(paramState);
	    });
}

void CCodeGen_AArch64::Emit_Param_Mem(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	m_params.push_back(
	    [this, src1](PARAM_STATE& paramState) {
		    auto paramReg = PrepareParam(paramState);
		    LoadMemoryInRegister(paramReg, src1);
		    CommitParam(paramState);
	    });
}

void CCodeGen_AArch64::Emit_Param_Cst(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	m_params.push_back(
	    [this, src1](PARAM_STATE& paramState) {
		    auto paramReg = PrepareParam(paramState);
		    LoadConstantInRegister(paramReg, src1->m_valueLow);
		    CommitParam(paramState);
	    });
}

void CCodeGen_AArch64::Emit_Param_Mem64(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	m_params.push_back(
	    [this, src1](PARAM_STATE& paramState) {
		    auto paramReg = PrepareParam64(paramState);
		    LoadMemory64InRegister(paramReg, src1);
		    CommitParam64(paramState);
	    });
}

void CCodeGen_AArch64::Emit_Param_Cst64(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	m_params.push_back(
	    [this, src1](PARAM_STATE& paramState) {
		    auto paramReg = PrepareParam64(paramState);
		    LoadConstant64InRegister(paramReg, src1->GetConstant64());
		    CommitParam64(paramState);
	    });
}

void CCodeGen_AArch64::Emit_Param_Reg128(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	m_params.push_back(
	    [this, src1](PARAM_STATE& paramState) {
		    auto paramReg = PrepareParam64(paramState);
		    uint32 paramBase = m_paramSpillBase + paramState.spillOffset;
		    m_assembler.Add(paramReg, CAArch64Assembler::xSP, paramBase, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
		    m_assembler.Str_1q(g_registersMd[src1->m_valueLow], CAArch64Assembler::xSP, paramBase);
		    paramState.spillOffset += 0x10;
		    CommitParam64(paramState);
	    });
}

void CCodeGen_AArch64::Emit_Param_Mem128(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	m_params.push_back(
	    [this, src1](PARAM_STATE& paramState) {
		    auto paramReg = PrepareParam64(paramState);
		    LoadMemory128AddressInRegister(paramReg, src1);
		    CommitParam64(paramState);
	    });
}

void CCodeGen_AArch64::Emit_Call(const STATEMENT& statement)
{
	ResetTempRegisterMdState();

	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	assert(src1->m_type == SYM_CONSTANTPTR);
	assert(src2->m_type == SYM_CONSTANT);

	unsigned int paramCount = src2->m_valueLow;
	PARAM_STATE paramState;

	for(unsigned int i = 0; i < paramCount; i++)
	{
		auto emitter(m_params.back());
		m_params.pop_back();
		emitter(paramState);
	}

	if(m_generateRelocatableCalls)
	{
		if(m_externalSymbolReferencedHandler)
		{
			auto position = m_stream->GetLength();
			m_externalSymbolReferencedHandler(src1->GetConstantPtr(), position, CCodeGen::SYMBOL_REF_TYPE::ARMV8_PCRELATIVE);
		}
		m_assembler.Bl(0);
	}
	else
	{
		auto fctAddressReg = GetNextTempRegister64();
		LoadRelocatablePointer64(fctAddressReg, src1->GetConstantPtr());
		m_assembler.Blr(fctAddressReg);
	}
}

void CCodeGen_AArch64::Emit_RetVal_Reg(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	assert(dst->m_type == SYM_REGISTER);
	m_assembler.Mov(g_registers[dst->m_valueLow], CAArch64Assembler::w0);
}

void CCodeGen_AArch64::Emit_RetVal_Tmp(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	assert(dst->m_type == SYM_TEMPORARY);
	StoreRegisterInMemory(dst, CAArch64Assembler::w0);
}

void CCodeGen_AArch64::Emit_RetVal_Mem64(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	StoreRegisterInMemory64(dst, CAArch64Assembler::x0);
}

void CCodeGen_AArch64::Emit_RetVal_Reg128(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();

	m_assembler.Ins_1d(g_registersMd[dst->m_valueLow], 0, CAArch64Assembler::x0);
	m_assembler.Ins_1d(g_registersMd[dst->m_valueLow], 1, CAArch64Assembler::x1);
}

void CCodeGen_AArch64::Emit_RetVal_Mem128(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();

	auto dstAddrReg = GetNextTempRegister64();

	LoadMemory128AddressInRegister(dstAddrReg, dst);
	m_assembler.Str(CAArch64Assembler::x0, dstAddrReg, 0);
	m_assembler.Str(CAArch64Assembler::x1, dstAddrReg, 8);
}

void CCodeGen_AArch64::Emit_ExternJmp(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	assert(src1->m_type == SYM_CONSTANTPTR);

	m_assembler.Mov(g_paramRegisters64[0], g_baseRegister);
	Emit_Epilog();

	if(m_fixedFrameExit)
	{
		//A C function: call it, then leave
		auto fctAddressReg = GetNextTempRegister64();
		LoadRelocatablePointer64(fctAddressReg, src1->GetConstantPtr());
		m_assembler.Blr(fctAddressReg);
		Emit_FixedFrameExit();
	}
	else if(m_generateRelocatableCalls)
	{
		if(m_externalSymbolReferencedHandler)
		{
			auto position = m_stream->GetLength();
			m_externalSymbolReferencedHandler(src1->GetConstantPtr(), position, CCodeGen::SYMBOL_REF_TYPE::ARMV8_PCRELATIVE);
		}
		m_assembler.B_offset(0);
	}
	else
	{
		auto fctAddressReg = GetNextTempRegister64();
		LoadRelocatablePointer64(fctAddressReg, src1->GetConstantPtr());
		m_assembler.Br(fctAddressReg);
	}
}

void CCodeGen_AArch64::Emit_ExternJmpDynamic(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	assert(src1->m_type == SYM_CONSTANTPTR);

	if(!m_fixedFrameExit)
	{
		m_assembler.Mov(g_paramRegisters64[0], g_baseRegister);
	}
	Emit_Epilog();
	auto fctAddressReg = m_fixedFrameExit ? CAArch64Assembler::x16 : GetNextTempRegister64();
	m_assembler.Ldr_Pc(fctAddressReg, 8);
	m_assembler.Br(fctAddressReg);

	//Write target function address
	if(m_externalSymbolReferencedHandler)
	{
		auto position = m_stream->GetLength();
		m_externalSymbolReferencedHandler(src1->GetConstantPtr(), position, CCodeGen::SYMBOL_REF_TYPE::NATIVE_POINTER);
	}
	m_stream->Write64(src1->GetConstantPtr());
}

void CCodeGen_AArch64::Emit_ExternJmpRef(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();

	//x16 isn't restored by the epilogue (allocated registers are)
	auto addressReg = PrepareSymbolRegisterUseRef(src1, CAArch64Assembler::x16);
	if(addressReg != CAArch64Assembler::x16)
	{
		m_assembler.Mov(CAArch64Assembler::x16, addressReg);
	}
	if(!m_fixedFrameExit)
	{
		m_assembler.Mov(g_paramRegisters64[0], g_baseRegister);
	}
	Emit_Epilog();
	m_assembler.Br(CAArch64Assembler::x16);
}

void CCodeGen_AArch64::Emit_ExternJmpCall(const STATEMENT& statement)
{
	assert(m_fixedFrameExit != nullptr);
	auto src1 = statement.src1->GetSymbol().get();
	auto branchSym = statement.src2->GetSymbol().get();
	auto nextSym = statement.src3->GetSymbol().get();

	//Load expectedReturnGuestPC before Emit_Epilog() releases the block's stack locals.
	auto expReg32 = PrepareSymbolRegisterUse(src1, CAArch64Assembler::w9);
	auto expReg64 = static_cast<CAArch64Assembler::REGISTER64>(expReg32);

	Emit_Epilog();

	//Cap hardware RAS depth at 16 nested calls (80 + 16*16 = 336 bytes below x29).
	auto tailLabel = m_assembler.CreateLabel();
	m_assembler.Mov_Sp(CAArch64Assembler::x10, CAArch64Assembler::xSP);
	m_assembler.Sub(CAArch64Assembler::x10, CAArch64Assembler::x29, CAArch64Assembler::x10);
	m_assembler.Cmp(CAArch64Assembler::x10, 336, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	m_assembler.BCc(CAArch64Assembler::CONDITION_CS, tailLabel);

	//Push {return_here, expectedReturnGuestPC}; return_here is +12 bytes after adr.
	m_assembler.Adr(CAArch64Assembler::x11, 12);
	m_assembler.Stp_PreIdx(CAArch64Assembler::x11, expReg64, CAArch64Assembler::xSP, -16);

	//bl_site: calls tail_branch (+20 bytes) when unlinked, patched to BL target when linked.
	m_assembler.Bl(20);

	//return_here (bl_site + 4): matches CPU hardware RAS! Directly enter LINK_SLOT_NEXT.
	m_assembler.Ldr_Pc(CAArch64Assembler::x16, 8);
	m_assembler.Br(CAArch64Assembler::x16);
	if(m_externalSymbolReferencedHandler)
	{
		auto position = m_stream->GetLength();
		m_externalSymbolReferencedHandler(nextSym->GetConstantPtr(), position, CCodeGen::SYMBOL_REF_TYPE::NATIVE_POINTER);
	}
	m_stream->Write64(nextSym->GetConstantPtr());

	//tail_branch / unlinked_branch_stub (bl_site + 20, branchLitOffset - 8):
	m_assembler.MarkLabel(tailLabel);
	m_assembler.Ldr_Pc(CAArch64Assembler::x16, 8);
	m_assembler.Br(CAArch64Assembler::x16);
	if(m_externalSymbolReferencedHandler)
	{
		auto position = m_stream->GetLength();
		m_externalSymbolReferencedHandler(branchSym->GetConstantPtr(), position, CCodeGen::SYMBOL_REF_TYPE::NATIVE_POINTER);
	}
	m_stream->Write64(branchSym->GetConstantPtr());
}

void CCodeGen_AArch64::Emit_ExternJmpCallRef(const STATEMENT& statement)
{
	assert(m_fixedFrameExit != nullptr);
	auto targetSym = statement.src1->GetSymbol().get();
	auto expSym = statement.src2->GetSymbol().get();
	auto nextSym = statement.src3->GetSymbol().get();

	auto addressReg = PrepareSymbolRegisterUseRef(targetSym, CAArch64Assembler::x16);
	if(addressReg != CAArch64Assembler::x16)
	{
		m_assembler.Mov(CAArch64Assembler::x16, addressReg);
	}
	auto expReg32 = PrepareSymbolRegisterUse(expSym, CAArch64Assembler::w9);
	auto expReg64 = static_cast<CAArch64Assembler::REGISTER64>(expReg32);

	Emit_Epilog();

	//Cap hardware RAS depth at 16 nested calls (80 + 16*16 = 336 bytes below x29).
	auto tailLabel = m_assembler.CreateLabel();
	m_assembler.Mov_Sp(CAArch64Assembler::x10, CAArch64Assembler::xSP);
	m_assembler.Sub(CAArch64Assembler::x10, CAArch64Assembler::x29, CAArch64Assembler::x10);
	m_assembler.Cmp(CAArch64Assembler::x10, 336, CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	m_assembler.BCc(CAArch64Assembler::CONDITION_CS, tailLabel);

	//Push {return_here, expectedReturnGuestPC}; return_here is +12 bytes after adr.
	m_assembler.Adr(CAArch64Assembler::x11, 12);
	m_assembler.Stp_PreIdx(CAArch64Assembler::x11, expReg64, CAArch64Assembler::xSP, -16);
	m_assembler.Blr(CAArch64Assembler::x16);

	//return_here: matches CPU hardware RAS! Directly enter LINK_SLOT_NEXT.
	m_assembler.Ldr_Pc(CAArch64Assembler::x16, 8);
	m_assembler.Br(CAArch64Assembler::x16);
	if(m_externalSymbolReferencedHandler)
	{
		auto position = m_stream->GetLength();
		m_externalSymbolReferencedHandler(nextSym->GetConstantPtr(), position, CCodeGen::SYMBOL_REF_TYPE::NATIVE_POINTER);
	}
	m_stream->Write64(nextSym->GetConstantPtr());

	m_assembler.MarkLabel(tailLabel);
	m_assembler.Br(CAArch64Assembler::x16);
}

void CCodeGen_AArch64::Emit_ExternJmpRasCheck(const STATEMENT& statement)
{
	if(!m_fixedFrameExit || (m_fixedFrameStackAlloc >= 2048)) return;
	auto src1 = statement.src1->GetSymbol().get();
	auto pcReg = PrepareSymbolRegisterUse(src1, CAArch64Assembler::w9);
	auto missLabel = m_assembler.CreateLabel();

	//Empty RAS has (x29 - sp) == 80 + m_fixedFrameStackAlloc.
	m_assembler.Mov_Sp(CAArch64Assembler::x10, CAArch64Assembler::xSP);
	m_assembler.Sub(CAArch64Assembler::x10, CAArch64Assembler::x29, CAArch64Assembler::x10);
	m_assembler.Cmp(CAArch64Assembler::x10, static_cast<uint16>(80 + m_fixedFrameStackAlloc), CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	m_assembler.BCc(CAArch64Assembler::CONDITION_LS, missLabel);

	//Check actual return nPC against pushed expectedReturnGuestPC.
	m_assembler.Ldr(CAArch64Assembler::w11, CAArch64Assembler::xSP, m_fixedFrameStackAlloc + 8);
	m_assembler.Cmp(pcReg, CAArch64Assembler::w11);
	m_assembler.BCc(CAArch64Assembler::CONDITION_NE, missLabel);

	//RAS hit: restore host return_here, pop block locals + RAS frame, and RET.
	m_assembler.Ldr(CAArch64Assembler::x30, CAArch64Assembler::xSP, m_fixedFrameStackAlloc);
	m_assembler.Add(CAArch64Assembler::xSP, CAArch64Assembler::xSP, static_cast<uint16>(m_fixedFrameStackAlloc + 16), CAArch64Assembler::ADDSUB_IMM_SHIFT_LSL0);
	m_assembler.Ret();

	m_assembler.MarkLabel(missLabel);
}

void CCodeGen_AArch64::Emit_Jmp(const STATEMENT& statement)
{
	ResetTempRegisterMdState();
	m_assembler.B(GetLabel(statement.jmpBlock));
}

void CCodeGen_AArch64::Emit_CondJmp(const STATEMENT& statement)
{
	auto label = GetLabel(statement.jmpBlock);
	auto conditionCode = GetConditionCode(statement.jmpCondition);
	m_assembler.BCc(conditionCode, label);
}

void CCodeGen_AArch64::Emit_CondJmp_AnyVar(const STATEMENT& statement)
{
	ResetTempRegisterMdState();

	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	m_assembler.Cmp(src1Reg, src2Reg);
	Emit_CondJmp(statement);
}

void CCodeGen_AArch64::Emit_CondJmp_VarCst(const STATEMENT& statement)
{
	ResetTempRegisterMdState();

	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	assert(src2->m_type == SYM_CONSTANT);

	if((src2->m_valueLow == 0) && ((statement.jmpCondition == CONDITION_NE) || (statement.jmpCondition == CONDITION_EQ)))
	{
		auto label = GetLabel(statement.jmpBlock);

		switch(statement.jmpCondition)
		{
		case CONDITION_EQ:
			m_assembler.Cbz(src1Reg, label);
			break;
		case CONDITION_NE:
			m_assembler.Cbnz(src1Reg, label);
			break;
		default:
			assert(false);
			break;
		}
	}
	else if(m_tbzSafe && (src2->m_valueLow == 0) && ((statement.jmpCondition == CONDITION_LT) || (statement.jmpCondition == CONDITION_GE)))
	{
		auto label = GetLabel(statement.jmpBlock);
		if(statement.jmpCondition == CONDITION_LT)
		{
			m_assembler.Tbnz(src1Reg, 31, label);
		}
		else
		{
			m_assembler.Tbz(src1Reg, 31, label);
		}
	}
	else
	{
		ADDSUB_IMM_PARAMS addSubImmParams;
		if(TryGetAddSubImmParams(src2->m_valueLow, addSubImmParams))
		{
			m_assembler.Cmp(src1Reg, addSubImmParams.imm, addSubImmParams.shiftType);
		}
		else if(TryGetAddSubImmParams(-static_cast<int32>(src2->m_valueLow), addSubImmParams))
		{
			m_assembler.Cmn(src1Reg, addSubImmParams.imm, addSubImmParams.shiftType);
		}
		else
		{
			auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
			m_assembler.Cmp(src1Reg, src2Reg);
		}

		Emit_CondJmp(statement);
	}
}

void CCodeGen_AArch64::Emit_CondJmp_Ref_VarCst(const STATEMENT& statement)
{
	ResetTempRegisterMdState();

	auto src1 = statement.src1->GetSymbol().get();
	FRAMEWORK_MAYBE_UNUSED auto src2 = statement.src2->GetSymbol().get();

	auto src1Reg = PrepareSymbolRegisterUseRef(src1, GetNextTempRegister64());

	assert(src2->m_type == SYM_CONSTANT);
	assert(src2->m_valueLow == 0);
	assert((statement.jmpCondition == CONDITION_NE) || (statement.jmpCondition == CONDITION_EQ));

	auto label = GetLabel(statement.jmpBlock);
	switch(statement.jmpCondition)
	{
	case CONDITION_EQ:
		m_assembler.Cbz(src1Reg, label);
		break;
	case CONDITION_NE:
		m_assembler.Cbnz(src1Reg, label);
		break;
	default:
		assert(false);
		break;
	}
}

void CCodeGen_AArch64::Cmp_GetFlag(CAArch64Assembler::REGISTER32 registerId, Jitter::CONDITION condition)
{
	auto conditionCode = GetConditionCode(condition);
	m_assembler.Cset(registerId, conditionCode);
}

void CCodeGen_AArch64::Emit_Cmp_VarAnyVar(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	m_assembler.Cmp(src1Reg, src2Reg);
	Cmp_GetFlag(dstReg, statement.jmpCondition);
	CommitSymbolRegister(dst, dstReg);
}

void CCodeGen_AArch64::Emit_Cmp_VarVarCst(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	assert(src2->m_type == SYM_CONSTANT);

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());

	ADDSUB_IMM_PARAMS addSubImmParams;
	if(TryGetAddSubImmParams(src2->m_valueLow, addSubImmParams))
	{
		m_assembler.Cmp(src1Reg, addSubImmParams.imm, addSubImmParams.shiftType);
	}
	else if(TryGetAddSubImmParams(-static_cast<int32>(src2->m_valueLow), addSubImmParams))
	{
		m_assembler.Cmn(src1Reg, addSubImmParams.imm, addSubImmParams.shiftType);
	}
	else
	{
		auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Cmp(src1Reg, src2Reg);
	}

	Cmp_GetFlag(dstReg, statement.jmpCondition);
	CommitSymbolRegister(dst, dstReg);
}

void CCodeGen_AArch64::Emit_Select_VarVarAnyAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();
	auto src3 = statement.src3->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	auto src3Reg = PrepareSymbolRegisterUse(src3, GetNextTempRegister());

	m_assembler.Tst(src1Reg, src1Reg);
	m_assembler.Csel(dstReg, src2Reg, src3Reg, CAArch64Assembler::CONDITION_NE);

	CommitSymbolRegister(dst, dstReg);
}

void CCodeGen_AArch64::Emit_CmpSelectP1_AnyVar(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());

	m_assembler.Cmp(src1Reg, src2Reg);
}

void CCodeGen_AArch64::Emit_CmpSelectP1_VarCst(const STATEMENT& statement)
{
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	assert(src2->m_type == SYM_CONSTANT);

	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());

	ADDSUB_IMM_PARAMS addSubImmParams;
	if(TryGetAddSubImmParams(src2->m_valueLow, addSubImmParams))
	{
		m_assembler.Cmp(src1Reg, addSubImmParams.imm, addSubImmParams.shiftType);
	}
	else if(TryGetAddSubImmParams(-static_cast<int32>(src2->m_valueLow), addSubImmParams))
	{
		m_assembler.Cmn(src1Reg, addSubImmParams.imm, addSubImmParams.shiftType);
	}
	else
	{
		auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
		m_assembler.Cmp(src1Reg, src2Reg);
	}
}

void CCodeGen_AArch64::Emit_CmpSelectP2_VarAnyAny(const STATEMENT& statement)
{
	auto dst = statement.dst->GetSymbol().get();
	auto src1 = statement.src1->GetSymbol().get();
	auto src2 = statement.src2->GetSymbol().get();

	auto dstReg = PrepareSymbolRegisterDef(dst, GetNextTempRegister());
	auto src1Reg = PrepareSymbolRegisterUse(src1, GetNextTempRegister());
	auto src2Reg = PrepareSymbolRegisterUse(src2, GetNextTempRegister());
	auto conditionCode = GetConditionCode(statement.jmpCondition);

	m_assembler.Csel(dstReg, src1Reg, src2Reg, conditionCode);

	CommitSymbolRegister(dst, dstReg);
}
