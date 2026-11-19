#include "Jitter.h"
#include <iostream>
#include <set>

#ifdef _DEBUG
//#define DUMP_STATEMENTS
#endif

#ifdef DUMP_STATEMENTS
#include <iostream>
#endif

using namespace Jitter;

void CJitter::AllocateRegisters(BASIC_BLOCK& basicBlock)
{
	auto& symbolTable = basicBlock.symbolTable;

	std::multimap<unsigned int, STATEMENT> loadStatements;
	std::multimap<unsigned int, STATEMENT> spillStatements;
#ifdef DUMP_STATEMENTS
	DumpStatementList(basicBlock.statements);
	std::cout << std::endl;
#endif

	//Register allocation is done per "range". A range is a sequence of instructions
	//that ends with a OP_CALL or with the block's end. We do allocation per range
	//because changes to relative symbols might need to be visible by functions
	//called by the block.

	//There's a downside to this which is that temporaries also get the same treatment
	//and are spilled at the end of a range which might not always be useful.
	//Keep in mind that a temporary can remain live across a OP_CALL.

	auto allocRanges = ComputeAllocationRanges(basicBlock);
	for(const auto& allocRange : allocRanges)
	{
		bool isLastRange = (allocRange.second + 1) == basicBlock.statements.size();

		SymbolRegAllocInfo symbolRegAllocs;
		ComputeLivenessForRange(basicBlock, allocRange, symbolRegAllocs);

		MarkAliasedSymbols(basicBlock, allocRange, symbolRegAllocs);

		bool rangeHasCall = false;
		bool rangeHasRetval = false;
		for(const auto& statementInfo : ConstIndexedStatementList(basicBlock.statements))
		{
			const auto& idx = statementInfo.index;
			if(idx < allocRange.first) continue;
			if(idx > allocRange.second) break;
			OPERATION op = statementInfo.statement.op;
			if((op == OP_CALL) || (op == OP_PARAM) || (op == OP_PARAM_RET))
			{
				rangeHasCall = true;
				break;
			}
			if(op == OP_RETVAL)
			{
				rangeHasRetval = true;
			}
		}

		//OP_RETVAL reads return registers (w0/x1) at the start of the range, so keep w3..w7 (first 5 caller-saved)
		//available in post-call ranges while reserving w0..w2 for ranges with neither call nor retval.
		unsigned int maxCallerSaved = rangeHasCall ? 0U : (rangeHasRetval ? 5U : m_codeGen->GetAvailableCallerSavedRegisterCount());
		AssociateSymbolsToRegisters(symbolRegAllocs, maxCallerSaved);

		//Replace all references to symbols by references to allocated registers
		for(const auto& statementInfo : IndexedStatementList(basicBlock.statements))
		{
			auto& statement(statementInfo.statement);
			const auto& statementIdx(statementInfo.index);
			if(statementIdx < allocRange.first) continue;
			if(statementIdx > allocRange.second) break;

			statement.VisitOperands(
			    [&](SymbolRefPtr& symbolRef, bool) {
				    auto symbol = symbolRef->GetSymbol();
				    auto symbolRegAllocIterator = symbolRegAllocs.find(symbol);
				    if(symbolRegAllocIterator != std::end(symbolRegAllocs))
				    {
					    const auto& symbolRegAlloc = symbolRegAllocIterator->second;
					    if(symbolRegAlloc.registerId != -1)
					    {
						    symbolRef = MakeSymbolRef(
						        symbolTable.MakeSymbol(symbolRegAlloc.registerType, symbolRegAlloc.registerId));
					    }
				    }
			    });
		}

		//Page accesses call their proxy on their slow path: tell them which registers hold relatives (to store
		//before the call and reload after) and which hold temporaries the call could clobber.
		for(const auto& statementInfo : IndexedStatementList(basicBlock.statements))
		{
			auto& statement(statementInfo.statement);
			const auto& statementIdx(statementInfo.index);
			if(statementIdx < allocRange.first) continue;
			if(statementIdx > allocRange.second) break;
			if(!IsPageAccessOperation(statement.op)) continue;

			auto sync = std::make_shared<std::vector<STATEMENT::PAGE_ACCESS_SYNC>>();
			for(const auto& symbolRegAllocPair : symbolRegAllocs)
			{
				const auto& symbol = symbolRegAllocPair.first;
				const auto& symbolRegAlloc = symbolRegAllocPair.second;
				if(symbolRegAlloc.registerId == -1) continue;
				if((statementIdx < symbolRegAlloc.liveStart) || (statementIdx > symbolRegAlloc.liveEnd)) continue;
				if(symbol->IsTemporary() && (statementIdx == symbolRegAlloc.liveStart) &&
				   (symbolRegAlloc.firstDef == statementIdx) && (symbolRegAlloc.firstUse != statementIdx))
				{
					//Defined by this page access itself; nothing live in the register before the call.
					continue;
				}
				STATEMENT::PAGE_ACCESS_SYNC entry;
				entry.symbol = symbol;
				entry.reg = symbolTable.MakeSymbol(symbolRegAlloc.registerType, symbolRegAlloc.registerId);
				//Written in its register before this statement (a relative must be stored for the proxy to see it)
				entry.store = (symbolRegAlloc.firstDef != -1) && (static_cast<unsigned int>(symbolRegAlloc.firstDef) < statementIdx);
				sync->push_back(entry);
			}
			statement.pageAccessSync = std::move(sync);
		}

		//Prepare load and spills at exact live-range boundaries so registers can be reused across disjoint intervals
		for(const auto& symbolRegAllocPair : symbolRegAllocs)
		{
			const auto& symbol = symbolRegAllocPair.first;
			const auto& symbolRegAlloc = symbolRegAllocPair.second;

			//Check if it's actually allocated
			if(symbolRegAlloc.registerId == -1) continue;

			//Do we need to load register before first use?
			if((symbolRegAlloc.firstUse != -1) && (symbolRegAlloc.firstUse <= symbolRegAlloc.firstDef))
			{
				STATEMENT statement;
				statement.op = OP_MOV;
				statement.dst = std::make_shared<CSymbolRef>(
				    symbolTable.MakeSymbol(symbolRegAlloc.registerType, symbolRegAlloc.registerId));
				statement.src1 = std::make_shared<CSymbolRef>(symbol);

				loadStatements.insert(std::make_pair(symbolRegAlloc.liveStart, statement));
			}

			//If symbol is defined, save it at the end of its live range
			//Exception: Temporaries can be discarded if we're in the last range of the block
			bool deadTemporary = symbol->IsTemporary() && isLastRange;
			if(!deadTemporary && (symbolRegAlloc.firstDef != -1))
			{
				STATEMENT statement;
				statement.op = OP_MOV;
				statement.dst = std::make_shared<CSymbolRef>(symbol);
				statement.src1 = std::make_shared<CSymbolRef>(
				    symbolTable.MakeSymbol(symbolRegAlloc.registerType, symbolRegAlloc.registerId));

				spillStatements.insert(std::make_pair(symbolRegAlloc.liveEnd, statement));
			}
		}
	}

#ifdef DUMP_STATEMENTS
	DumpStatementList(basicBlock.statements);
	std::cout << std::endl;
#endif

	std::map<unsigned int, StatementList::const_iterator> loadPoints;
	std::map<unsigned int, StatementList::const_iterator> spillPoints;

	//Load
	for(const auto& statementInfo : ConstIndexedStatementList(basicBlock.statements))
	{
		const auto& statementIdx(statementInfo.index);
		if(loadStatements.find(statementIdx) != std::end(loadStatements))
		{
			loadPoints.insert(std::make_pair(statementIdx, statementInfo.iterator));
		}
	}

	//Spill
	for(const auto& statementInfo : ConstIndexedStatementList(basicBlock.statements))
	{
		const auto& statementIdx(statementInfo.index);
		if(spillStatements.find(statementIdx) != std::end(spillStatements))
		{
			const auto& statement = statementInfo.statement;
			auto statementIterator = statementInfo.iterator;
			if(
			    (statement.op != OP_CONDJMP) &&
			    (statement.op != OP_JMP) &&
			    (statement.op != OP_CALL) &&
			    (statement.op != OP_EXTERNJMP) &&
			    (statement.op != OP_EXTERNJMP_DYN) &&
			    (statement.op != OP_EXTERNJMP_REF) &&
			    (statement.op != OP_EXTERNJMP_CALL) &&
			    (statement.op != OP_EXTERNJMP_CALL_REF) &&
			    (statement.op != OP_EXTERNJMP_RAS_CHECK))
			{
				statementIterator++;
			}
			spillPoints.insert(std::make_pair(statementIdx, statementIterator));
		}
	}

	//Insert spills BEFORE loads so at a shared boundary (spill of k-1, load of k) the old register value is saved before the new one is loaded
	for(const auto& spillPoint : spillPoints)
	{
		unsigned int statementIndex = spillPoint.first;
		for(auto statementIterator = spillStatements.lower_bound(statementIndex);
		    statementIterator != spillStatements.upper_bound(statementIndex);
		    statementIterator++)
		{
			const auto& statement(statementIterator->second);
			basicBlock.statements.insert(spillPoint.second, statement);
		}
	}

	for(const auto& loadPoint : loadPoints)
	{
		unsigned int statementIndex = loadPoint.first;
		for(auto statementIterator = loadStatements.lower_bound(statementIndex);
		    statementIterator != loadStatements.upper_bound(statementIndex);
		    statementIterator++)
		{
			const auto& statement(statementIterator->second);
			basicBlock.statements.insert(loadPoint.second, statement);
		}
	}

#ifdef DUMP_STATEMENTS
	DumpStatementList(basicBlock.statements);
	std::cout << std::endl;
#endif
}

void CJitter::AssociateSymbolsToRegisters(SymbolRegAllocInfo& symbolRegAllocs, unsigned int maxCallerSaved) const
{
	//Some notes:
	//- MD and FP registers are lumped together since MD registers are used for both
	//  MD and FP operations on all of our target platforms.
	//- Intervals are strictly disjoint (endA < startB) so two symbols with non-overlapping
	//  live ranges safely share the same hardware register.

	const unsigned int callerSavedAvail = std::min(maxCallerSaved, m_codeGen->GetAvailableCallerSavedRegisterCount());
	const unsigned int gpRegCount = m_codeGen->GetAvailableRegisterCount() + callerSavedAvail;
	const unsigned int mdRegCount = m_codeGen->GetAvailableMdRegisterCount();
	std::vector<std::vector<std::pair<unsigned int, unsigned int>>> gpIntervals(gpRegCount);
	std::vector<std::vector<std::pair<unsigned int, unsigned int>>> mdIntervals(mdRegCount);

	auto isRegisterAllocatable =
	    [](SYM_TYPE symbolType) {
		    return (symbolType == SYM_RELATIVE) || (symbolType == SYM_TEMPORARY) ||
		           (symbolType == SYM_REL_REFERENCE) || (symbolType == SYM_TMP_REFERENCE) ||
		           (symbolType == SYM_FP_RELATIVE32) || (symbolType == SYM_FP_TEMPORARY32) ||
		           (symbolType == SYM_RELATIVE128) || (symbolType == SYM_TEMPORARY128);
	    };

	//Sort symbols by register-savings weight (temporaries save both store and load)
	std::list<SymbolRegAllocInfo::value_type*> sortedSymbols;
	for(auto& symbolRegAllocPair : symbolRegAllocs)
	{
		const auto& symbol(symbolRegAllocPair.first);
		const auto& symbolRegAlloc(symbolRegAllocPair.second);
		if(!isRegisterAllocatable(symbol->m_type)) continue;
		if(symbolRegAlloc.aliased) continue;
		//A relative touched only once (single read or single write, e.g. 64-bit sign-ext half)
		//still needs 1 load or 1 store if register-allocated, gaining nothing while consuming a register.
		if(!symbol->IsTemporary() && (symbolRegAlloc.useCount <= 1)) continue;
		sortedSymbols.push_back(&symbolRegAllocPair);
	}
	sortedSymbols.sort(
	    [](SymbolRegAllocInfo::value_type* symbolRegAllocPair1, SymbolRegAllocInfo::value_type* symbolRegAllocPair2) {
		    const auto& symbol1(symbolRegAllocPair1->first);
		    const auto& symbol2(symbolRegAllocPair2->first);
		    const auto& symbolRegAlloc1(symbolRegAllocPair1->second);
		    const auto& symbolRegAlloc2(symbolRegAllocPair2->second);
		    unsigned int weight1 = symbolRegAlloc1.useCount + (symbol1->IsTemporary() ? 1U : 0U);
		    unsigned int weight2 = symbolRegAlloc2.useCount + (symbol2->IsTemporary() ? 1U : 0U);
		    if(weight1 == weight2)
		    {
			    if(symbol1->m_type == symbol2->m_type)
			    {
				    return symbol1->m_valueLow > symbol2->m_valueLow;
			    }
			    else
			    {
				    return symbol1->m_type > symbol2->m_type;
			    }
		    }
		    else
		    {
			    return weight1 > weight2;
		    }
	    });

	auto tryAssignRegister = [](std::vector<std::vector<std::pair<unsigned int, unsigned int>>>& regIntervals,
	                            unsigned int liveStart, unsigned int liveEnd) -> int {
		for(unsigned int r = 0; r < regIntervals.size(); r++)
		{
			bool conflict = false;
			for(const auto& iv : regIntervals[r])
			{
				if(!(iv.second < liveStart || liveEnd < iv.first))
				{
					conflict = true;
					break;
				}
			}
			if(!conflict)
			{
				regIntervals[r].push_back({liveStart, liveEnd});
				return static_cast<int>(r);
			}
		}
		return -1;
	};

	for(auto& symbolRegAllocPair : sortedSymbols)
	{
		const auto& symbol = symbolRegAllocPair->first;
		auto& symbolRegAlloc = symbolRegAllocPair->second;

		int assigned = -1;
		auto registerSymbolType = SYM_REGISTER;
		if((symbol->m_type == SYM_RELATIVE) || (symbol->m_type == SYM_TEMPORARY))
		{
			assigned = tryAssignRegister(gpIntervals, symbolRegAlloc.liveStart, symbolRegAlloc.liveEnd);
			registerSymbolType = SYM_REGISTER;
		}
		else if((symbol->m_type == SYM_REL_REFERENCE) || (symbol->m_type == SYM_TMP_REFERENCE))
		{
			assigned = tryAssignRegister(gpIntervals, symbolRegAlloc.liveStart, symbolRegAlloc.liveEnd);
			registerSymbolType = SYM_REG_REFERENCE;
		}
		else if((symbol->m_type == SYM_FP_RELATIVE32) || (symbol->m_type == SYM_FP_TEMPORARY32))
		{
			assigned = tryAssignRegister(mdIntervals, symbolRegAlloc.liveStart, symbolRegAlloc.liveEnd);
			registerSymbolType = SYM_FP_REGISTER32;
		}
		else if((symbol->m_type == SYM_RELATIVE128) || (symbol->m_type == SYM_TEMPORARY128))
		{
			assigned = tryAssignRegister(mdIntervals, symbolRegAlloc.liveStart, symbolRegAlloc.liveEnd);
			registerSymbolType = SYM_REGISTER128;
		}
		if(assigned >= 0)
		{
			symbolRegAlloc.registerType = registerSymbolType;
			symbolRegAlloc.registerId = static_cast<unsigned int>(assigned);
		}
	}
}

CJitter::AllocationRangeArray CJitter::ComputeAllocationRanges(const BASIC_BLOCK& basicBlock)
{
	AllocationRangeArray result;
	unsigned int currentStart = 0;
	for(const auto& statementInfo : ConstIndexedStatementList(basicBlock.statements))
	{
		const auto& statement(statementInfo.statement);
		const auto& statementIdx(statementInfo.index);
		if(statement.op == OP_CALL)
		{
			//Gotta split here
			result.push_back(std::make_pair(currentStart, statementIdx));
			currentStart = statementIdx + 1;
		}
	}
	result.push_back(std::make_pair(currentStart, basicBlock.statements.size() - 1));
	return result;
}

void CJitter::ComputeLivenessForRange(const BASIC_BLOCK& basicBlock, const AllocationRange& allocRange, SymbolRegAllocInfo& symbolRegAllocs) const
{
	for(const auto& statementInfo : ConstIndexedStatementList(basicBlock.statements))
	{
		const auto& statement(statementInfo.statement);
		unsigned int statementIdx(statementInfo.index);
		if(statementIdx < allocRange.first) continue;
		if(statementIdx > allocRange.second) continue;

		statement.VisitDestination(
		    [&](const SymbolRefPtr& symbolRef, bool) {
			    auto symbol(symbolRef->GetSymbol());
			    auto& symbolRegAlloc = symbolRegAllocs[symbol];
			    symbolRegAlloc.useCount++;
			    if(symbolRegAlloc.firstDef == -1)
			    {
				    symbolRegAlloc.firstDef = statementIdx;
			    }
			    if((symbolRegAlloc.lastDef == -1) || (statementIdx > symbolRegAlloc.lastDef))
			    {
				    symbolRegAlloc.lastDef = statementIdx;
			    }
		    });

		statement.VisitSources(
		    [&](const SymbolRefPtr& symbolRef, bool) {
			    auto symbol(symbolRef->GetSymbol());
			    auto& symbolRegAlloc = symbolRegAllocs[symbol];
			    symbolRegAlloc.useCount++;
			    if(symbolRegAlloc.firstUse == -1)
			    {
				    symbolRegAlloc.firstUse = statementIdx;
			    }
			    unsigned int effectiveLastUse = statementIdx;
			    //OP_PARAM/OP_PARAM_RET defer reading their register operand until the OP_CALL at allocRange.second.
			    if((statement.op == OP_PARAM) || (statement.op == OP_PARAM_RET))
			    {
				    effectiveLastUse = allocRange.second;
			    }
			    if((symbolRegAlloc.lastUse == -1) || (effectiveLastUse > symbolRegAlloc.lastUse))
			    {
				    symbolRegAlloc.lastUse = effectiveLastUse;
			    }
		    });
	}

	for(auto& symbolRegAllocPair : symbolRegAllocs)
	{
		auto& info = symbolRegAllocPair.second;
		unsigned int minIdx = allocRange.second;
		unsigned int maxIdx = allocRange.first;
		if(info.firstUse != -1)
		{
			minIdx = std::min(minIdx, info.firstUse);
			maxIdx = std::max(maxIdx, info.lastUse);
		}
		if(info.firstDef != -1)
		{
			minIdx = std::min(minIdx, info.firstDef);
			maxIdx = std::max(maxIdx, info.lastDef);
		}
		info.liveStart = minIdx;
		info.liveEnd = maxIdx;
	}
}

void CJitter::MarkAliasedSymbols(const BASIC_BLOCK& basicBlock, const AllocationRange& allocRange, SymbolRegAllocInfo& symbolRegAllocs) const
{
	for(const auto& statementInfo : ConstIndexedStatementList(basicBlock.statements))
	{
		auto& statement(statementInfo.statement);
		const auto& statementIdx(statementInfo.index);
		if(statementIdx < allocRange.first) continue;
		if(statementIdx > allocRange.second) break;
		if(statement.op == OP_PARAM_RET)
		{
			//This symbol will end up being written to by the callee, thus will be aliased
			auto& symbolRegAlloc = symbolRegAllocs[statement.src1->GetSymbol()];
			symbolRegAlloc.aliased = true;
		}
		for(auto& symbolRegAlloc : symbolRegAllocs)
		{
			if(symbolRegAlloc.second.aliased) continue;
			auto testedSymbol = symbolRegAlloc.first;
			statement.VisitOperands(
			    [&](const SymbolRefPtr& symbolRef, bool) {
				    auto symbol = symbolRef->GetSymbol();
				    if(symbol->Equals(testedSymbol.get())) return;
				    if(symbol->Aliases(testedSymbol.get()))
				    {
					    symbolRegAlloc.second.aliased = true;
				    }
			    });
		}
	}
}
