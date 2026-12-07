#include "AST.h"

#include "File.h"
#include "typechecker/TypeSystem.h"

#include "utils/Hash.h"
#include "utils/Log.h"

#include <stdio.h>


void initNode(Node* node, NodeType type, int start)
{
	node->type = type;
	node->start = start;
}

void initType(TypeNode* type, NodeType nodeType, TypeKind typeKind, int start)
{
	initNode((Node*)type, nodeType, start);
	type->typeKind = typeKind;
}

void initSymbolTable(SymbolTable* symbols, Arena* arena, int initialCapacity)
{
	// todo check if power of 2

	symbols->slots = nullptr;
	symbols->capacity = 0;
	symbols->count = 0;

	symbols->arena = arena;

	if (initialCapacity > 0)
	{
		symbols->slots = arena->alloc<Symbol>(initialCapacity);
		symbols->capacity = 0;
	}
}

static void growSymbolTable(SymbolTable* symbols)
{
	int newCapacity = symbols->capacity == 0 ? 8 : symbols->capacity * 2;

	Symbol* newSlots = symbols->arena->alloc<Symbol>(newCapacity);

	uint32_t mask = newCapacity - 1;

	for (int i = 0; i < symbols->capacity; i++)
	{
		Symbol* slot = &symbols->slots[i];

		if (slot->key)
		{
			uint32_t index = slot->key & mask;
			Symbol* newSlot = &newSlots[index];

			while (true)
			{
				if (!newSlot->key)
				{
					*newSlot = *slot;
					break;
				}

				index = (index + 1) & mask;
				newSlot = &newSlots[index];
			}
		}
	}

	symbols->slots = newSlots;
	symbols->capacity = newCapacity;
}

static void validateSymbolTable(SymbolTable* symbols)
{
	for (int i = 0; i < symbols->capacity; i++)
	{
		Symbol* slot = &symbols->slots[i];
		if (slot->key)
		{
			SnekAssert((slot->key & (symbols->capacity - 1)) == i || i != 0 || symbols->capacity != 1024 || (slot->key & (symbols->capacity - 1)) == 1023);
			if (slot->type == SYMBOL_FUNCTION_SET)
			{
				if (slot->functionSet.count > 0)
				{
					for (int j = 0; j < slot->functionSet.count; j++)
					{
						SnekAssert(compareString(slot->functionSet.overloads[j].declaration->name, slot->name));
					}
				}
			}
		}
	}
}

Symbol* insertSymbol(SymbolTable* symbols, StringView identifier, SymbolType type, Node* declaration, FileHandle file)
{
	//validateSymbolTable(symbols);

	if (symbols->count * 4 >= symbols->capacity * 3)
	{
		growSymbolTable(symbols);

		//validateSymbolTable(symbols);
	}

	uint32_t mask = symbols->capacity - 1;
	uint32_t h = hash(identifier);
	uint32_t index = h & mask;

	for (int i = 0; i < symbols->capacity; i++)
	{
		Symbol* slot = &symbols->slots[index];

		if (!slot->key)
		{
			*slot = {};
			slot->key = h;
			slot->name = identifier;
			slot->type = type;
			slot->file = file;

			if (type == SYMBOL_FUNCTION_SET)
			{
				SnekAssert(declaration->type == NODE_FUNCTION);

				slot->declaration = nullptr;
				slot->functionSet.count = 0;
				slot->functionSet.capacity = 8;
				slot->functionSet.overloads = symbols->arena->alloc<FunctionOverload>(slot->functionSet.capacity);
				slot->functionSet.overloads[0] = {
					.declaration = &declaration->function,
					.file = file,
				};
				slot->functionSet.count++;
				slot->file = 0;

				SnekAssert(compareString(declaration->function.name, identifier));
			}
			else
			{
				slot->declaration = declaration;
			}

			//validateSymbolTable(symbols);

			symbols->count++;
			return slot;
		}

		if (slot->key == h && slot->type == type)
		{
			if (slot->type == SYMBOL_FUNCTION_SET)
			{
				if (slot->type != type)
					return nullptr;

				SnekAssert(declaration->type == NODE_FUNCTION);

				SnekAssert(slot->functionSet.count < 8);

				if (slot->functionSet.count == slot->functionSet.capacity)
				{
					FunctionOverload* newOverloads = symbols->arena->alloc<FunctionOverload>(slot->functionSet.capacity *= 2);
					memcpy(newOverloads, slot->functionSet.overloads, slot->functionSet.count * sizeof(FunctionOverload));
					slot->functionSet.overloads = newOverloads;
				}

				slot->functionSet.overloads[slot->functionSet.count++] = {
					.declaration = &declaration->function,
					.file = file,
				};

				//validateSymbolTable(symbols);

				SnekAssert(compareString(slot->name, identifier));

				return slot;
			}
			else
			{
				return nullptr;
			}
		}

		index = (index + 1) & mask;
	}

	SnekAssert(false);
	return nullptr;
}

Symbol* lookupSymbol(SymbolTable* symbols, StringView identifier, SymbolType type)
{
	if (!symbols->count) return nullptr;

	uint32_t mask = symbols->capacity - 1;
	uint32_t h = hash(identifier);
	uint32_t index = h & mask;

	for (int i = 0; i < symbols->capacity; i++)
	{
		Symbol* slot = &symbols->slots[index];

		if (!slot->key)
			return nullptr;

		if (slot->key == h && slot->type == type)
			return slot;

		index = (index + 1) & mask;
	}

	return nullptr;
}

Symbol* lookupSymbol(SymbolTable* symbols, uint32_t h, SymbolType type)
{
	if (!symbols->count) return nullptr;

	uint32_t mask = symbols->capacity - 1;
	uint32_t index = h & mask;

	for (int i = 0; i < symbols->capacity; i++)
	{
		Symbol* slot = &symbols->slots[index];

		if (!slot->key)
			return nullptr;

		if (slot->key == h)
			return slot;

		index = (index + 1) & mask;
	}

	return nullptr;
}

Symbol* getIdentifierSymbol(Scope* globalScope, Identifier* identifier)
{
	if (identifier->resolvedSymbol)
		return identifier->resolvedSymbol;
	if (File* file = getFileFromHandle(identifier->resolvedSymbolHandle.file))
	{
		if (Symbol* symbol = lookupSymbol(&file->ast.fileScope->symbols, identifier->resolvedSymbolHandle.symbol, identifier->resolvedSymbolHandle.type))
			return symbol;
	}
	return lookupSymbol(&globalScope->symbols, identifier->resolvedSymbolHandle.symbol, identifier->resolvedSymbolHandle.type);
}

Symbol* getMemberAccessSymbol(Scope* globalScope, MemberAccess* member)
{
	if (member->resolvedSymbol)
		return member->resolvedSymbol;
	if (File* file = getFileFromHandle(member->resolvedSymbolHandle.file))
	{
		if (Symbol* symbol = lookupSymbol(&file->ast.fileScope->symbols, member->resolvedSymbolHandle.symbol, member->resolvedSymbolHandle.type))
			return symbol;
	}
	return lookupSymbol(&globalScope->symbols, member->resolvedSymbolHandle.symbol, member->resolvedSymbolHandle.type);
}

Symbol* getNamedTypeSymbol(Scope* globalScope, NamedType* namedType)
{
	if (namedType->symbol)
		return namedType->symbol;
	if (File* file = getFileFromHandle(namedType->symbolHandle.file))
	{
		if (Symbol* symbol = lookupSymbol(&file->ast.fileScope->symbols, namedType->symbolHandle.symbol, namedType->symbolHandle.type))
			return symbol;
	}
	return lookupSymbol(&globalScope->symbols, namedType->symbolHandle.symbol, namedType->symbolHandle.type);
}

int getFieldIndex(StringView name, int numFields, StringView* fieldNames)
{
	for (int i = 0; i < numFields; i++)
	{
		if (compareString(name, fieldNames[i]))
		{
			return i;
		}
	}
	return -1;
}

int getEnumValue(StringView name, int numValues, EnumValue** values)
{
	for (int i = 0; i < numValues; i++)
	{
		if (compareString(name, values[i]->name))
			return i;
	}
	return -1;
}

VariableDeclarator* getDeclarator(VariableDeclaration* variable, StringView name)
{
	for (int i = 0; i < variable->numDeclarators; i++)
	{
		if (compareString(variable->declarators[i].name, name))
			return &variable->declarators[i];
	}
	return nullptr;
}

VariableDeclarator* getDeclarator(GlobalVariable* variable, StringView name)
{
	for (int i = 0; i < variable->numDeclarators; i++)
	{
		if (compareString(variable->declarators[i].name, name))
			return &variable->declarators[i];
	}
	return nullptr;
}

bool isConstant(Scope* globalScope, Expression* expression)
{
	Node* node = (Node*)expression;

	if (!expression)
		return false;

	if (expression->type == NODE_INT_LITERAL)
	{
		return true;
	}
	else if (expression->type == NODE_FLOAT_LITERAL)
	{
		return true;
	}
	else if (expression->type == NODE_STRING_LITERAL)
	{
		return true;
	}
	else if (expression->type == NODE_CHAR_LITERAL)
	{
		return true;
	}
	else if (expression->type == NODE_TRUE)
	{
		return true;
	}
	else if (expression->type == NODE_FALSE)
	{
		return true;
	}
	else if (expression->type == NODE_NULL_LITERAL)
	{
		return true;
	}
	else if (expression->type == NODE_IDENTIFIER)
	{
		Identifier* identifier = &node->identifier;
		if (Symbol* symbol = getIdentifierSymbol(globalScope, identifier))
		{
			if (symbol->type == SYMBOL_VARIABLE)
			{
				Node* node = symbol->declaration;
				if (node->type == NODE_VARIABLE_DECLARATION)
				{
					VariableDeclaration* variableDeclaration = &node->variableDeclaration;
					return variableDeclaration->storage & STORAGE_CONSTANT;
				}
				else if (node->type == NODE_GLOBAL_VARIABLE)
				{
					GlobalVariable* globalVariable = &node->globalVariable;
					return globalVariable->storage & STORAGE_CONSTANT;
				}
			}
		}
	}
	else if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		return isConstant(globalScope, ((CompoundExpression*)expression)->value);
	}
	else if (expression->type == NODE_EXPRESSION_LIST)
	{
		ExpressionList* expressionList = (ExpressionList*)expression;
		for (int i = 0; i < expressionList->numValues; i++)
		{
			if (!isConstant(globalScope, expressionList->values[i]))
				return false;
		}
		return true;
	}
	else if (expression->type == NODE_ARRAY_INITIALIZER)
	{
		ArrayInitializer* arrayInitializer = (ArrayInitializer*)expression;
		for (int i = 0; i < arrayInitializer->numValues; i++)
		{
			if (!isConstant(globalScope, arrayInitializer->values[i]))
				return false;
		}
		return true;
	}
	else if (expression->type == NODE_BINARY_OPERATOR)
	{
		BinaryOperator* binaryOperator = (BinaryOperator*)expression;
		return isConstant(globalScope, binaryOperator->left) && isConstant(globalScope, binaryOperator->right);
	}
	else if (expression->type == NODE_CAST)
	{
		return isConstant(globalScope, ((Cast*)expression)->expression);
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = (UnaryOperator*)expression;
		return isConstant(globalScope, unaryOperator->operand);
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* member = &node->memberAccess;
		Type* operandType = member->operand->inferredType;

		if (member->operand->type == NODE_STRING_LITERAL)
		{
			StringLiteral* string = (StringLiteral*)member->operand;
			if (compareString(member->name, "length"))
			{
				return true;
			}
		}
		else if (member->operand->type == NODE_IDENTIFIER)
		{
			if (operandType->typeKind == TYPE_TYPE)
			{
				Identifier* typeName = (Identifier*)member->operand;
				if (Symbol* symbol = getIdentifierSymbol(globalScope, typeName))
				{
					if (symbol->declaration->type == NODE_ENUM)
					{
						return true;
					}
				}
			}
		}
		if (operandType->typeKind == TYPE_ARRAY && operandType->array.size != 0 && member->index == 1)
		{
			return true;
		}
	}
	else if (expression->type == NODE_TERNARY_CONDITION)
	{
		TernaryCondition* ternary = (TernaryCondition*)expression;
		return isConstant(globalScope, ternary->condition) && isConstant(globalScope, ternary->then) && isConstant(globalScope, ternary->else_);
	}

	return false;
}

bool isLValue(Scope* globalScope, Expression* expression)
{
	if (expression->type == NODE_IDENTIFIER)
	{
		Identifier* identifier = (Identifier*)expression;
		if (Symbol* symbol = getIdentifierSymbol(globalScope, identifier))
		{
			if (symbol->type == SYMBOL_VARIABLE)
			{
				Node* declaration = symbol->declaration;
				if (declaration->type == NODE_VARIABLE_DECLARATION)
				{
					VariableDeclaration* variable = &declaration->variableDeclaration;
					bool isConstant = variable->storage & STORAGE_CONSTANT;
					return !isConstant;
				}
				else if (declaration->type == NODE_PARAMETER)
				{
					return true;
				}
				else if (declaration->type == NODE_GLOBAL_VARIABLE)
				{
					GlobalVariable* globalVariable = &declaration->globalVariable;
					bool isConstant = globalVariable->storage & STORAGE_CONSTANT;
					return !isConstant;
				}
				else if (declaration->type == NODE_FOR)
				{
					return true;
				}
				else
				{
					SnekAssert(false);
				}
			}
		}
		return false;
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* member = (MemberAccess*)expression;

		Type* operandType = member->operand->inferredType;
		return operandType->typeKind == TYPE_STRUCT || operandType->typeKind == TYPE_UNION ||
			operandType->typeKind == TYPE_POINTER && (operandType->pointer.elementType->typeKind == TYPE_STRUCT || operandType->pointer.elementType->typeKind == TYPE_UNION);
	}
	else if (expression->type == NODE_ARRAY_SUBSCRIPT)
	{
		return true;
	}
	else if (expression->type == NODE_CAST)
	{
		Cast* cast = (Cast*)expression;
		if (cast->targetType)
		{
			switch (cast->targetType->inferredType->typeKind)
			{
			case TYPE_ANY:
			case TYPE_STRING:
			case TYPE_STRUCT:
			case TYPE_UNION:
			case TYPE_ENUM:
			case TYPE_ALIAS:
			case TYPE_POINTER:
			case TYPE_OPTIONAL:
			case TYPE_FUNCTION:
			case TYPE_ARRAY:
				return true;
			default:
				return false;
			}
		}
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = (UnaryOperator*)expression;

		if (unaryOperator->op == OPERATOR_DEREFERENCE)
			return true;
		else if (unaryOperator->op == OPERATOR_INCREMENT_PREFIX || unaryOperator->op == OPERATOR_DECREMENT_PREFIX)
			return true;
	}
	else if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		CompoundExpression* compound = (CompoundExpression*)expression;
		return isLValue(globalScope, compound->value);
	}

	return false;
}

bool constantFold(Scope* globalScope, Expression* expression, int64_t* value)
{
	Node* node = (Node*)expression;
	if (expression->type == NODE_INT_LITERAL)
	{
		*value = (int64_t)node->intLiteral.intValue;
		return true;
	}
	else if (expression->type == NODE_IDENTIFIER)
	{
		Identifier* identifier = &node->identifier;
		if (Symbol* symbol = getIdentifierSymbol(globalScope, identifier))
		{
			if (symbol->type == SYMBOL_VARIABLE)
			{
				Node* node = symbol->declaration;
				if (node->type == NODE_VARIABLE_DECLARATION)
				{
					VariableDeclaration* variableDeclaration = &node->variableDeclaration;
					if (variableDeclaration->storage & STORAGE_CONSTANT)
					{
						for (int i = 0; i < variableDeclaration->numDeclarators; i++)
						{
							if (compareString(variableDeclaration->declarators[i].name, identifier->name))
							{
								if (variableDeclaration->declarators[i].value)
								{
									SnekAssert(isIntegerType(variableDeclaration->declarators[i].value->inferredType));
									return constantFold(globalScope, variableDeclaration->declarators[i].value, value);
								}
								break;
							}
						}
					}
				}
				else if (node->type == NODE_GLOBAL_VARIABLE)
				{
					GlobalVariable* globalVariable = &node->globalVariable;
					if (globalVariable->storage & STORAGE_CONSTANT)
					{
						for (int i = 0; i < globalVariable->numDeclarators; i++)
						{
							if (compareString(globalVariable->declarators[i].name, identifier->name))
							{
								if (globalVariable->declarators[i].value)
								{
									SnekAssert(isIntegerType(globalVariable->declarators[i].value->inferredType));
									return constantFold(globalScope, globalVariable->declarators[i].value, value);
								}
							}
						}
					}
				}
			}
		}
	}
	else if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		CompoundExpression* compound = &node->compoundExpression;
		SnekAssert(isIntegerType(compound->value->inferredType));
		return constantFold(globalScope, compound->value, value);
	}
	else if (expression->type == NODE_BINARY_OPERATOR)
	{
		BinaryOperator* binaryOperator = &node->binaryOperator;

		int64_t left, right;
		if (constantFold(globalScope, binaryOperator->left, &left) && constantFold(globalScope, binaryOperator->right, &right))
		{
			if (binaryOperator->op == OPERATOR_MULTIPLY)
			{
				*value = left * right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_DIVIDE)
			{
				*value = left / right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_MODULO)
			{
				*value = left % right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_ADD)
			{
				*value = left + right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_SUBTRACT)
			{
				*value = left - right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_BITSHIFT_LEFT)
			{
				*value = left << right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_BITSHIFT_RIGHT)
			{
				*value = left >> right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_LESS)
			{
				*value = left < right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_LESS_EQUALS)
			{
				*value = left <= right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_GREATER)
			{
				*value = left > right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_GREATER_EQUALS)
			{
				*value = left >= right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_EQUALS)
			{
				*value = left == right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_NOT_EQUALS)
			{
				*value = left != right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_BITWISE_AND)
			{
				*value = left & right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_BITWISE_XOR)
			{
				*value = left ^ right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_BITWISE_OR)
			{
				*value = left | right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_LOGICAL_AND)
			{
				*value = left && right;
				return true;
			}
			else if (binaryOperator->op == OPERATOR_LOGICAL_OR)
			{
				*value = left || right;
				return true;
			}
		}
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = &node->unaryOperator;

		int64_t operandValue;
		if (constantFold(globalScope, unaryOperator->operand, &operandValue))
		{
			if (unaryOperator->op == OPERATOR_INCREMENT_PREFIX)
			{
				*value = operandValue + 1;
				return true;
			}
			else if (unaryOperator->op == OPERATOR_DECREMENT_PREFIX)
			{
				*value = operandValue - 1;
				return true;
			}
			else if (unaryOperator->op == OPERATOR_PLUS_PREFIX)
			{
				*value = operandValue;
				return true;
			}
			else if (unaryOperator->op == OPERATOR_MINUS_PREFIX)
			{
				*value = -operandValue;
				return true;
			}
			else if (unaryOperator->op == OPERATOR_LOGICAL_NOT)
			{
				*value = !operandValue;
				return true;
			}
			else if (unaryOperator->op == OPERATOR_BITWISE_NOT)
			{
				*value = ~operandValue;
				return true;
			}
		}
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* member = &node->memberAccess;
		Type* operandType = member->operand->inferredType;

		if (member->operand->type == NODE_STRING_LITERAL)
		{
			StringLiteral* string = (StringLiteral*)member->operand;
			if (compareString(member->name, "length"))
			{
				*value = string->value.length;
				return true;
			}
		}
		else if (member->operand->type == NODE_IDENTIFIER)
		{
			if (operandType->typeKind == TYPE_TYPE)
			{
				Identifier* typeName = (Identifier*)member->operand;
				if (Symbol* symbol = getIdentifierSymbol(globalScope, typeName))
				{
					if (symbol->declaration->type == NODE_ENUM)
					{
						Enum* enum_ = &symbol->declaration->enum_;
						int index = getEnumValue(member->name, enum_->numValues, enum_->values);
						if (index != -1)
						{
							EnumValue* enumValue = enum_->values[index];
							if (enumValue->value)
							{
								return constantFold(globalScope, enumValue->value, value);
							}
							else
							{
								for (int i = index - 1; i >= 0; i--)
								{
									EnumValue* previousEnumValue = enum_->values[i];
									if (previousEnumValue->value)
									{
										int64_t previousValue = constantFold(globalScope, previousEnumValue->value, value);
										*value = previousValue + (index - i);
										return true;
									}
									else if (i == 0)
									{
										*value = index;
										return true;
									}
								}
							}
						}
					}
				}
			}
		}
		if (operandType->typeKind == TYPE_ARRAY && operandType->array.size != 0 && member->index == 1)
		{
			*value = operandType->array.size;
			return true;
		}
	}
	else if (expression->type == NODE_TERNARY_CONDITION)
	{
		TernaryCondition* ternary = &node->ternaryCondition;

		int64_t condition, then, else_;
		if (constantFold(globalScope, ternary->condition, &condition) && constantFold(globalScope, ternary->then, &then) && constantFold(globalScope, ternary->else_, &else_))
		{
			*value = condition ? then : else_;
			return true;
		}
	}
	else if (expression->type == NODE_CAST)
	{
		return constantFold(globalScope, node->cast.expression, value);
	}

	return false;
}

static void resetField(Field* field);
static void resetParameter(Parameter* parameter);

static void resetType(TypeNode* type)
{
	type->inferredType = nullptr;

	if (type->type == NODE_STRUCT_TYPE)
	{
		StructType* structType = (StructType*)type;
		for (int i = 0; i < structType->numFields; i++)
		{
			if (structType->fields[i])
				resetField(structType->fields[i]);
		}
	}
	else if (type->type == NODE_UNION_TYPE)
	{
		UnionType* unionType = (UnionType*)type;
		for (int i = 0; i < unionType->numFields; i++)
		{
			if (unionType->fields[i])
				resetField(unionType->fields[i]);
		}
	}
	else if (type->type == NODE_POINTER_TYPE)
	{
		PointerType* pointerType = (PointerType*)type;
		if (pointerType->elementType)
			resetType(pointerType->elementType);
	}
	else if (type->type == NODE_OPTIONAL_TYPE)
	{
		OptionalType* optionalType = (OptionalType*)type;
		if (optionalType->elementType)
			resetType(optionalType->elementType);
	}
	else if (type->type == NODE_FUNCTION_TYPE)
	{
		FunctionType* functionType = (FunctionType*)type;
		for (int i = 0; i < functionType->numParams; i++)
		{
			if (functionType->params[i])
				resetParameter(functionType->params[i]);
		}
		if (functionType->returnType)
		{
			resetType(functionType->returnType);
		}
	}
	else if (type->type == NODE_TUPLE_TYPE)
	{
		TupleType* tupleType = (TupleType*)type;
		for (int i = 0; i < tupleType->numElementTypes; i++)
		{
			if (tupleType->elementTypes[i])
				resetType(tupleType->elementTypes[i]);
		}
	}
	else if (type->type == NODE_ARRAY_TYPE)
	{
		ArrayType* arrayType = (ArrayType*)type;
		if (arrayType->elementType)
			resetType(arrayType->elementType);
		if (arrayType->size)
			resetExpression(&arrayType->size);
	}
}

void resetExpression(Expression** ref)
{
	Expression* expression = *ref;

	expression->inferredType = nullptr;

	if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		CompoundExpression* compound = (CompoundExpression*)expression;
		if (compound->value)
			resetExpression(&compound->value);
	}
	else if (expression->type == NODE_EXPRESSION_LIST)
	{
		ExpressionList* expressionList = (ExpressionList*)expression;
		for (int i = 0; i < expressionList->numValues; i++)
		{
			if (expressionList->values[i])
				resetExpression(&expressionList->values[i]);
		}
	}
	else if (expression->type == NODE_ARRAY_INITIALIZER)
	{
		ArrayInitializer* arrayInitializer = (ArrayInitializer*)expression;
		for (int i = 0; i < arrayInitializer->numValues; i++)
		{
			if (arrayInitializer->values[i])
				resetExpression(&arrayInitializer->values[i]);
		}
	}
	else if (expression->type == NODE_BINARY_OPERATOR)
	{
		BinaryOperator* binaryOperator = (BinaryOperator*)expression;
		if (binaryOperator->left)
			resetExpression(&binaryOperator->left);
		if (binaryOperator->right)
			resetExpression(&binaryOperator->right);
	}
	else if (expression->type == NODE_CAST)
	{
		Cast* cast = (Cast*)expression;

		if (cast->expression)
			resetExpression(&cast->expression);
		if (cast->targetType)
			resetType(cast->targetType);

		if (cast->implicit)
		{
			*ref = cast->expression;
		}
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = (UnaryOperator*)expression;
		if (unaryOperator->operand)
			resetExpression(&unaryOperator->operand);
	}
	else if (expression->type == NODE_FUNCTION_CALL)
	{
		FunctionCall* functionCall = (FunctionCall*)expression;
		if (functionCall->expression)
			resetExpression(&functionCall->expression);
		for (int i = 0; i < functionCall->numArgs; i++)
		{
			if (functionCall->args[i])
				resetExpression(&functionCall->args[i]);
		}
	}
	else if (expression->type == NODE_ARRAY_SUBSCRIPT)
	{
		ArraySubscript* arraySubscript = (ArraySubscript*)expression;
		if (arraySubscript->operand)
			resetExpression(&arraySubscript->operand);
		if (arraySubscript->arg)
			resetExpression(&arraySubscript->arg);
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* memberAccess = (MemberAccess*)expression;
		if (memberAccess->operand)
			resetExpression(&memberAccess->operand);
	}
	else if (expression->type == NODE_TERNARY_CONDITION)
	{
		TernaryCondition* ternaryCondition = (TernaryCondition*)expression;
		if (ternaryCondition->condition)
			resetExpression(&ternaryCondition->condition);
		if (ternaryCondition->then)
			resetExpression(&ternaryCondition->then);
		if (ternaryCondition->else_)
			resetExpression(&ternaryCondition->else_);
	}
}

static void resetStatement(Statement* statement)
{
	if (statement->type == NODE_BLOCK_STATEMENT)
	{
		BlockStatement* block = (BlockStatement*)statement;
		for (int i = 0; i < block->numStatements; i++)
		{
			if (block->statements[i])
				resetStatement(block->statements[i]);
		}
	}
	else if (statement->type == NODE_IF)
	{
		If* if_ = (If*)statement;
		if (if_->condition)
			resetExpression(&if_->condition);
		if (if_->then)
			resetStatement(if_->then);
		if (if_->else_)
			resetStatement(if_->else_);
	}
	else if (statement->type == NODE_WHILE)
	{
		While* while_ = (While*)statement;
		if (while_->condition)
			resetExpression(&while_->condition);
		if (while_->then)
			resetStatement(while_->then);
	}
	else if (statement->type == NODE_FOR)
	{
		For* for_ = (For*)statement;
		if (for_->startValue)
			resetExpression(&for_->startValue);
		if (for_->compareValue)
			resetExpression(&for_->compareValue);
		if (for_->body)
			resetStatement(for_->body);
	}
	else if (statement->type == NODE_RETURN)
	{
		Return* return_ = (Return*)statement;
		if (return_->value)
			resetExpression(&return_->value);
	}
	else if (statement->type == NODE_DEFER)
	{
		Defer* defer = (Defer*)statement;
		if (defer->body)
			resetStatement(defer->body);
	}
	else if (statement->type == NODE_VARIABLE_DECLARATION)
	{
		VariableDeclaration* variableDeclaration = (VariableDeclaration*)statement;
		if (variableDeclaration->type)
			resetType(variableDeclaration->variableType);
		for (int i = 0; i < variableDeclaration->numDeclarators; i++)
		{
			if (variableDeclaration->declarators[i].value)
				resetExpression(&variableDeclaration->declarators[i].value);
		}
	}
	else if (statement->type == NODE_ASSIGNMENT)
	{
		Assignment* assignment = (Assignment*)statement;
		if (assignment->expression)
			resetExpression(&assignment->expression);
		if (assignment->value)
			resetExpression(&assignment->value);
	}
	else if (statement->type == NODE_EXPRESSION_STATEMENT)
	{
		ExpressionStatement* expression = (ExpressionStatement*)statement;
		if (expression->expression)
			resetExpression(&expression->expression);
	}
}

static void resetField(Field* field)
{
	resetType(field->variableType);
	for (int i = 0; i < field->numDeclarators; i++)
	{
		if (field->declarators[i].value)
			resetExpression(&field->declarators[i].value);
	}
}

static void resetParameter(Parameter* parameter)
{
	resetType(parameter->paramType);
}

static void resetEnumValue(EnumValue* enumValue)
{
	if (enumValue->value)
		resetExpression(&enumValue->value);
}

void resetFunction(Function* function)
{
	function->scope = nullptr;

	if (function->returnType)
	{
		resetType(function->returnType);
	}

	for (int i = 0; i < function->numParams; i++)
	{
		if (function->params[i])
			resetParameter(function->params[i]);
	}
	if (function->value)
	{
		resetExpression(&function->value);
	}
	else
	{
		for (int i = 0; i < function->numStatements; i++)
		{
			if (function->statements[i])
				resetStatement(function->statements[i]);
		}
	}
}

static void resetDeclaration(Node* declaration)
{
	if (declaration->type == NODE_STRUCT)
	{
		Struct* struct_ = (Struct*)declaration;
		for (int i = 0; i < struct_->numFields; i++)
		{
			resetField(struct_->fields[i]);
		}
	}
	else if (declaration->type == NODE_UNION)
	{
		Union* union_ = (Union*)declaration;
		for (int i = 0; i < union_->numFields; i++)
		{
			resetField(union_->fields[i]);
		}
	}
	else if (declaration->type == NODE_ENUM)
	{
		Enum* enum_ = (Enum*)declaration;
		for (int i = 0; i < enum_->numValues; i++)
		{
			resetEnumValue(enum_->values[i]);
		}
	}
	else if (declaration->type == NODE_TYPEDEF)
	{
		Typedef* typedef_ = (Typedef*)declaration;
		if (typedef_->value)
			resetType(typedef_->value);
	}
	else if (declaration->type == NODE_FUNCTION)
	{
		Function* function = (Function*)declaration;
		resetFunction(function);
	}
	else if (declaration->type == NODE_GLOBAL_VARIABLE)
	{
		GlobalVariable* globalVariable = &declaration->globalVariable;
		resetType(globalVariable->variableType);
		for (int i = 0; i < globalVariable->numDeclarators; i++)
		{
			if (globalVariable->declarators[i].value)
				resetExpression(&globalVariable->declarators[i].value);
		}
	}
	else if (declaration->type == NODE_MACRO)
	{
	}
	else if (declaration->type == NODE_IMPORT)
	{
	}
}

void resetAST(AST* ast)
{
	ast->fileScope = nullptr;

	for (int i = 0; i < ast->numDeclarations; i++)
	{
		resetDeclaration(ast->declarations[i]);
	}
}

static void traverseExpression(Expression* expression, Scope* scope, ASTVisitor_t visitor, void* userPtr);
static void traverseField(Field* field, Scope* scope, ASTVisitor_t visitor, void* userPtr);
static void traverseParameter(Parameter* parameter, Scope* scope, ASTVisitor_t visitor, void* userPtr);

static void traverseType(TypeNode* type, Scope* scope, ASTVisitor_t visitor, void* userPtr)
{
	if (!visitor((Node*)type, scope, userPtr))
		return;

	if (type->type == NODE_STRUCT_TYPE)
	{
		StructType* structType = (StructType*)type;
		for (int i = 0; i < structType->numFields; i++)
		{
			if (structType->fields[i])
				traverseField(structType->fields[i], scope, visitor, userPtr);
		}
	}
	else if (type->type == NODE_UNION_TYPE)
	{
		UnionType* unionType = (UnionType*)type;
		for (int i = 0; i < unionType->numFields; i++)
		{
			if (unionType->fields[i])
				traverseField(unionType->fields[i], scope, visitor, userPtr);
		}
	}
	else if (type->type == NODE_POINTER_TYPE)
	{
		PointerType* pointerType = (PointerType*)type;
		if (pointerType->elementType)
			traverseType(pointerType->elementType, scope, visitor, userPtr);
	}
	else if (type->type == NODE_OPTIONAL_TYPE)
	{
		OptionalType* optionalType = (OptionalType*)type;
		if (optionalType->elementType)
			traverseType(optionalType->elementType, scope, visitor, userPtr);
	}
	else if (type->type == NODE_FUNCTION_TYPE)
	{
		FunctionType* functionType = (FunctionType*)type;
		for (int i = 0; i < functionType->numParams; i++)
		{
			if (functionType->params[i])
				traverseParameter(functionType->params[i], scope, visitor, userPtr);
		}
		if (functionType->returnType)
		{
			traverseType(functionType->returnType, scope, visitor, userPtr);
		}
	}
	else if (type->type == NODE_TUPLE_TYPE)
	{
		TupleType* tupleType = (TupleType*)type;
		for (int i = 0; i < tupleType->numElementTypes; i++)
		{
			if (tupleType->elementTypes[i])
				traverseType(tupleType->elementTypes[i], scope, visitor, userPtr);
		}
	}
	else if (type->type == NODE_ARRAY_TYPE)
	{
		ArrayType* arrayType = (ArrayType*)type;
		if (arrayType->elementType)
			traverseType(arrayType->elementType, scope, visitor, userPtr);
		if (arrayType->size)
			traverseExpression(arrayType->size, scope, visitor, userPtr);
	}
}

static void traverseExpression(Expression* expression, Scope* scope, ASTVisitor_t visitor, void* userPtr)
{
	if (!visitor((Node*)expression, scope, userPtr))
		return;

	if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		CompoundExpression* compound = (CompoundExpression*)expression;
		if (compound->value)
			traverseExpression(compound->value, scope, visitor, userPtr);
	}
	else if (expression->type == NODE_EXPRESSION_LIST)
	{
		ExpressionList* expressionList = (ExpressionList*)expression;
		for (int i = 0; i < expressionList->numValues; i++)
		{
			if (expressionList->values[i])
				traverseExpression(expressionList->values[i], scope, visitor, userPtr);
		}
	}
	else if (expression->type == NODE_ARRAY_INITIALIZER)
	{
		ArrayInitializer* arrayInitializer = (ArrayInitializer*)expression;
		for (int i = 0; i < arrayInitializer->numValues; i++)
		{
			if (arrayInitializer->values[i])
				traverseExpression(arrayInitializer->values[i], scope, visitor, userPtr);
		}
	}
	else if (expression->type == NODE_BINARY_OPERATOR)
	{
		BinaryOperator* binaryOperator = (BinaryOperator*)expression;
		if (binaryOperator->left)
			traverseExpression(binaryOperator->left, scope, visitor, userPtr);
		if (binaryOperator->right)
			traverseExpression(binaryOperator->right, scope, visitor, userPtr);
	}
	else if (expression->type == NODE_CAST)
	{
		Cast* cast = (Cast*)expression;
		if (cast->expression)
			traverseExpression(cast->expression, scope, visitor, userPtr);
		if (cast->targetType)
			traverseType(cast->targetType, scope, visitor, userPtr);
	}
	else if (expression->type == NODE_SIZEOF)
	{
		Sizeof* sizeof_ = (Sizeof*)expression;
		if (sizeof_->expression)
			traverseExpression(sizeof_->expression, scope, visitor, userPtr);
		else if (sizeof_->targetType)
			traverseType(sizeof_->targetType, scope, visitor, userPtr);
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = (UnaryOperator*)expression;
		if (unaryOperator->operand)
			traverseExpression(unaryOperator->operand, scope, visitor, userPtr);
	}
	else if (expression->type == NODE_FUNCTION_CALL)
	{
		FunctionCall* functionCall = (FunctionCall*)expression;
		if (functionCall->expression)
			traverseExpression(functionCall->expression, scope, visitor, userPtr);
		for (int i = 0; i < functionCall->numArgs; i++)
		{
			if (functionCall->args[i])
				traverseExpression(functionCall->args[i], scope, visitor, userPtr);
		}
	}
	else if (expression->type == NODE_ARRAY_SUBSCRIPT)
	{
		ArraySubscript* arraySubscript = (ArraySubscript*)expression;
		if (arraySubscript->operand)
			traverseExpression(arraySubscript->operand, scope, visitor, userPtr);
		if (arraySubscript->arg)
			traverseExpression(arraySubscript->arg, scope, visitor, userPtr);
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* memberAccess = (MemberAccess*)expression;
		if (memberAccess->operand)
			traverseExpression(memberAccess->operand, scope, visitor, userPtr);
	}
	else if (expression->type == NODE_TERNARY_CONDITION)
	{
		TernaryCondition* ternaryCondition = (TernaryCondition*)expression;
		if (ternaryCondition->condition)
			traverseExpression(ternaryCondition->condition, scope, visitor, userPtr);
		if (ternaryCondition->then)
			traverseExpression(ternaryCondition->then, scope, visitor, userPtr);
		if (ternaryCondition->else_)
			traverseExpression(ternaryCondition->else_, scope, visitor, userPtr);
	}
}

static void traverseStatement(Statement* statement, Scope* scope, ASTVisitor_t visitor, void* userPtr)
{
	if (!visitor((Node*)statement, scope, userPtr))
		return;

	if (statement->type == NODE_BLOCK_STATEMENT)
	{
		BlockStatement* block = (BlockStatement*)statement;
		for (int i = 0; i < block->numStatements; i++)
		{
			if (block->statements[i])
				traverseStatement(block->statements[i], block->scope, visitor, userPtr);
		}
	}
	else if (statement->type == NODE_IF)
	{
		If* if_ = (If*)statement;
		if (if_->condition)
			traverseExpression(if_->condition, scope, visitor, userPtr);
		if (if_->then)
			traverseStatement(if_->then, scope, visitor, userPtr);
		if (if_->else_)
			traverseStatement(if_->else_, scope, visitor, userPtr);
	}
	else if (statement->type == NODE_WHILE)
	{
		While* while_ = (While*)statement;
		if (while_->condition)
			traverseExpression(while_->condition, scope, visitor, userPtr);
		if (while_->then)
			traverseStatement(while_->then, scope, visitor, userPtr);
	}
	else if (statement->type == NODE_FOR)
	{
		For* for_ = (For*)statement;
		if (for_->startValue)
			traverseExpression(for_->startValue, for_->scope, visitor, userPtr);
		if (for_->compareValue)
			traverseExpression(for_->compareValue, for_->scope, visitor, userPtr);
		if (for_->body)
			traverseStatement(for_->body, for_->scope, visitor, userPtr);
	}
	else if (statement->type == NODE_RETURN)
	{
		Return* return_ = (Return*)statement;
		if (return_->value)
			traverseExpression(return_->value, scope, visitor, userPtr);
	}
	else if (statement->type == NODE_DEFER)
	{
		Defer* defer = (Defer*)statement;
		if (defer->body)
			traverseStatement(defer->body, scope, visitor, userPtr);
	}
	else if (statement->type == NODE_VARIABLE_DECLARATION)
	{
		VariableDeclaration* variableDeclaration = (VariableDeclaration*)statement;
		if (variableDeclaration->type)
			traverseType(variableDeclaration->variableType, scope, visitor, userPtr);
		for (int i = 0; i < variableDeclaration->numDeclarators; i++)
		{
			if (variableDeclaration->declarators[i].value)
				traverseExpression(variableDeclaration->declarators[i].value, scope, visitor, userPtr);
		}
	}
	else if (statement->type == NODE_ASSIGNMENT)
	{
		Assignment* assignment = (Assignment*)statement;
		if (assignment->expression)
			traverseExpression(assignment->expression, scope, visitor, userPtr);
		if (assignment->value)
			traverseExpression(assignment->value, scope, visitor, userPtr);
	}
	else if (statement->type == NODE_EXPRESSION_STATEMENT)
	{
		ExpressionStatement* expression = (ExpressionStatement*)statement;
		if (expression->expression)
			traverseExpression(expression->expression, scope, visitor, userPtr);
	}
}

static void traverseField(Field* field, Scope* scope, ASTVisitor_t visitor, void* userPtr)
{
	if (!visitor((Node*)field, scope, userPtr))
		return;

	traverseType(field->variableType, scope, visitor, userPtr);
	for (int i = 0; i < field->numDeclarators; i++)
	{
		if (field->declarators[i].value)
			traverseExpression(field->declarators[i].value, scope, visitor, userPtr);
	}
}

static void traverseParameter(Parameter* parameter, Scope* scope, ASTVisitor_t visitor, void* userPtr)
{
	if (!visitor((Node*)parameter, scope, userPtr))
		return;

	traverseType(parameter->paramType, scope, visitor, userPtr);
}

static void traverseEnumValue(EnumValue* enumValue, Scope* scope, ASTVisitor_t visitor, void* userPtr)
{
	if (!visitor((Node*)enumValue, scope, userPtr))
		return;

	if (enumValue->value)
		traverseExpression(enumValue->value, scope, visitor, userPtr);
}

static void traverseDeclaration(Node* declaration, Scope* scope, ASTVisitor_t visitor, void* userPtr)
{
	if (!visitor(declaration, scope, userPtr))
		return;

	if (declaration->type == NODE_STRUCT)
	{
		Struct* struct_ = (Struct*)declaration;
		for (int i = 0; i < struct_->numFields; i++)
		{
			traverseField(struct_->fields[i], scope, visitor, userPtr);
		}
	}
	else if (declaration->type == NODE_UNION)
	{
		Union* union_ = (Union*)declaration;
		for (int i = 0; i < union_->numFields; i++)
		{
			traverseField(union_->fields[i], scope, visitor, userPtr);
		}
	}
	else if (declaration->type == NODE_ENUM)
	{
		Enum* enum_ = (Enum*)declaration;
		for (int i = 0; i < enum_->numValues; i++)
		{
			traverseEnumValue(enum_->values[i], scope, visitor, userPtr);
		}
	}
	else if (declaration->type == NODE_TYPEDEF)
	{
		Typedef* typedef_ = (Typedef*)declaration;
		if (typedef_->value)
			traverseType(typedef_->value, scope, visitor, userPtr);
	}
	else if (declaration->type == NODE_FUNCTION)
	{
		Function* function = (Function*)declaration;

		if (function->returnType)
		{
			traverseType(function->returnType, scope, visitor, userPtr);
		}

		for (int i = 0; i < function->numParams; i++)
		{
			if (function->params[i])
				traverseParameter(function->params[i], function->scope, visitor, userPtr);
		}
		if (function->value)
		{
			traverseExpression(function->value, function->scope, visitor, userPtr);
		}
		else
		{
			for (int i = 0; i < function->numStatements; i++)
			{
				if (function->statements[i])
					traverseStatement(function->statements[i], function->scope, visitor, userPtr);
			}
		}
	}
	else if (declaration->type == NODE_GLOBAL_VARIABLE)
	{
		GlobalVariable* globalVariable = &declaration->globalVariable;
		traverseType(globalVariable->variableType, scope, visitor, userPtr);
		for (int i = 0; i < globalVariable->numDeclarators; i++)
		{
			if (globalVariable->declarators[i].value)
				traverseExpression(globalVariable->declarators[i].value, scope, visitor, userPtr);
		}
	}
	else if (declaration->type == NODE_MACRO)
	{
	}
	else if (declaration->type == NODE_IMPORT)
	{
	}
}

void traverseAST(AST* ast, ASTVisitor_t visitor, void* userPtr)
{
	for (int i = 0; i < ast->numDeclarations; i++)
	{
		traverseDeclaration(ast->declarations[i], ast->fileScope, visitor, userPtr);
	}
}

static TypeNode* copyType(TypeNode* type, Arena* arena);
static Expression* copyExpression(Expression* expression, Arena* arena);

static Field* copyField(Field* field, Arena* arena)
{
	Field* copy = arena->copy(field);
	copy->variableType = copyType(field->variableType, arena);
	for (int i = 0; i < field->numDeclarators; i++)
	{
		if (field->declarators[i].value)
			copy->declarators[i].value = copyExpression(field->declarators[i].value, arena);
	}
	return copy;
}

static Parameter* copyParameter(Parameter* parameter, Arena* arena)
{
	Parameter* copy = arena->copy(parameter);
	copy->paramType = copyType(parameter->paramType, arena);
	return copy;
}

static TypeNode* copyType(TypeNode* type, Arena* arena)
{
	if (type->type == NODE_PRIMITIVE_TYPE)
	{
		return arena->copy(type);
	}
	else if (type->type == NODE_NAMED_TYPE)
	{
		NamedType* namedType = (NamedType*)type;
		NamedType* copy = arena->copy(namedType);
		if (namedType->isGeneric)
		{
			for (int i = 0; i < namedType->numGenericArgs; i++)
			{
				if (namedType->genericArgs[i])
					copy->genericArgs[i] = copyType(namedType->genericArgs[i], arena);
			}
		}
		return copy;
	}
	else if (type->type == NODE_STRUCT_TYPE)
	{
		StructType* structType = (StructType*)type;
		StructType* copy = arena->copy(structType);
		for (int i = 0; i < structType->numFields; i++)
		{
			if (structType->fields[i])
				copy->fields[i] = copyField(structType->fields[i], arena);
		}
		return copy;
	}
	else if (type->type == NODE_UNION_TYPE)
	{
		UnionType* unionType = (UnionType*)type;
		UnionType* copy = arena->copy(unionType);
		for (int i = 0; i < unionType->numFields; i++)
		{
			if (unionType->fields[i])
				copy->fields[i] = copyField(unionType->fields[i], arena);
		}
		return copy;
	}
	else if (type->type == NODE_POINTER_TYPE)
	{
		PointerType* pointerType = (PointerType*)type;
		PointerType* copy = arena->copy(pointerType);
		if (pointerType->elementType)
			copy->elementType = copyType(pointerType->elementType, arena);
		return copy;
	}
	else if (type->type == NODE_OPTIONAL_TYPE)
	{
		OptionalType* optionalType = (OptionalType*)type;
		OptionalType* copy = arena->copy(optionalType);
		if (optionalType->elementType)
			copy->elementType = copyType(optionalType->elementType, arena);
		return copy;
	}
	else if (type->type == NODE_FUNCTION_TYPE)
	{
		FunctionType* functionType = (FunctionType*)type;
		FunctionType* copy = arena->copy(functionType);
		for (int i = 0; i < functionType->numParams; i++)
		{
			if (functionType->params[i])
				copy->params[i] = copyParameter(functionType->params[i], arena);
		}
		if (functionType->returnType)
		{
			copy->returnType = copyType(functionType->returnType, arena);
		}
		return copy;
	}
	else if (type->type == NODE_TUPLE_TYPE)
	{
		TupleType* tupleType = (TupleType*)type;
		TupleType* copy = arena->copy(tupleType);
		for (int i = 0; i < tupleType->numElementTypes; i++)
		{
			if (tupleType->elementTypes[i])
				copy->elementTypes[i] = copyType(tupleType->elementTypes[i], arena);
		}
		return copy;
	}
	else if (type->type == NODE_ARRAY_TYPE)
	{
		ArrayType* arrayType = (ArrayType*)type;
		ArrayType* copy = arena->copy(arrayType);
		if (arrayType->elementType)
			copy->elementType = copyType(arrayType->elementType, arena);
		if (arrayType->size)
			copy->size = copyExpression(arrayType->size, arena);
		return copy;
	}

	SnekAssert(false);
	return nullptr;
}

static Expression* copyExpression(Expression* expression, Arena* arena)
{
	if (expression->type == NODE_INT_LITERAL)
	{
		IntLiteral* intLiteral = (IntLiteral*)expression;
		return arena->copy(intLiteral);
	}
	else if (expression->type == NODE_FLOAT_LITERAL)
	{
		FloatLiteral* floatLiteral = (FloatLiteral*)expression;
		return arena->copy(floatLiteral);
	}
	else if (expression->type == NODE_STRING_LITERAL)
	{
		StringLiteral* stringLiteral = (StringLiteral*)expression;
		return arena->copy(stringLiteral);
	}
	else if (expression->type == NODE_CHAR_LITERAL)
	{
		CharLiteral* charLiteral = (CharLiteral*)expression;
		return arena->copy(charLiteral);
	}
	else if (expression->type == NODE_TRUE)
	{
		return arena->copy(expression);
	}
	else if (expression->type == NODE_FALSE)
	{
		return arena->copy(expression);
	}
	else if (expression->type == NODE_NULL_LITERAL)
	{
		return arena->copy(expression);
	}
	else if (expression->type == NODE_IDENTIFIER)
	{
		Identifier* identifier = (Identifier*)expression;
		return arena->copy(identifier);
	}
	else if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		CompoundExpression* compound = (CompoundExpression*)expression;
		CompoundExpression* copy = arena->copy(compound);
		if (compound->value)
			copy->value = copyExpression(compound->value, arena);
		return copy;
	}
	else if (expression->type == NODE_EXPRESSION_LIST)
	{
		ExpressionList* expressionList = (ExpressionList*)expression;
		ExpressionList* copy = arena->copy(expressionList);
		for (int i = 0; i < expressionList->numValues; i++)
		{
			if (expressionList->values[i])
				copy->values[i] = copyExpression(expressionList->values[i], arena);
		}
		return copy;
	}
	else if (expression->type == NODE_ARRAY_INITIALIZER)
	{
		ArrayInitializer* arrayInitializer = (ArrayInitializer*)expression;
		ArrayInitializer* copy = arena->copy(arrayInitializer);
		for (int i = 0; i < arrayInitializer->numValues; i++)
		{
			if (arrayInitializer->values[i])
				copy->values[i] = copyExpression(arrayInitializer->values[i], arena);
		}
		return copy;
	}
	else if (expression->type == NODE_BINARY_OPERATOR)
	{
		BinaryOperator* binaryOperator = (BinaryOperator*)expression;
		BinaryOperator* copy = arena->copy(binaryOperator);
		if (binaryOperator->left)
			copy->left = copyExpression(binaryOperator->left, arena);
		if (binaryOperator->right)
			copy->right = copyExpression(binaryOperator->right, arena);
		return copy;
	}
	else if (expression->type == NODE_CAST)
	{
		Cast* cast = (Cast*)expression;
		Cast* copy = arena->copy(cast);
		if (cast->expression)
			copy->expression = copyExpression(cast->expression, arena);
		if (cast->targetType)
			copy->targetType = copyType(cast->targetType, arena);
		return copy;
	}
	else if (expression->type == NODE_SIZEOF)
	{
		Sizeof* sizeof_ = (Sizeof*)expression;
		Sizeof* copy = arena->copy(sizeof_);
		if (sizeof_->expression)
			copy->expression = copyExpression(sizeof_->expression, arena);
		else if (sizeof_->targetType)
			copy->targetType = copyType(sizeof_->targetType, arena);
		return copy;
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = (UnaryOperator*)expression;
		UnaryOperator* copy = arena->copy(unaryOperator);
		if (unaryOperator->operand)
			copy->operand = copyExpression(unaryOperator->operand, arena);
		return copy;
	}
	else if (expression->type == NODE_FUNCTION_CALL)
	{
		FunctionCall* functionCall = (FunctionCall*)expression;
		FunctionCall* copy = arena->copy(functionCall);
		if (functionCall->expression)
			copy->expression = copyExpression(functionCall->expression, arena);
		for (int i = 0; i < functionCall->numArgs; i++)
		{
			if (functionCall->args[i])
				copy->args[i] = copyExpression(functionCall->args[i], arena);
		}
		return copy;
	}
	else if (expression->type == NODE_ARRAY_SUBSCRIPT)
	{
		ArraySubscript* arraySubscript = (ArraySubscript*)expression;
		ArraySubscript* copy = arena->copy(arraySubscript);
		if (arraySubscript->operand)
			copy->operand = copyExpression(arraySubscript->operand, arena);
		if (arraySubscript->arg)
			copy->arg = copyExpression(arraySubscript->arg, arena);
		return copy;
	}
	else if (expression->type == NODE_ARRAY_SLICE)
	{
		ArraySlice* arraySlice = (ArraySlice*)expression;
		ArraySlice* copy = arena->copy(arraySlice);
		if (arraySlice->operand)
			copy->operand = copyExpression(arraySlice->operand, arena);
		if (arraySlice->low)
			copy->low = copyExpression(arraySlice->low, arena);
		if (arraySlice->high)
			copy->high = copyExpression(arraySlice->high, arena);
		return copy;
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* memberAccess = (MemberAccess*)expression;
		MemberAccess* copy = arena->copy(memberAccess);
		if (memberAccess->operand)
			copy->operand = copyExpression(memberAccess->operand, arena);
		return copy;
	}
	else if (expression->type == NODE_TERNARY_CONDITION)
	{
		TernaryCondition* ternaryCondition = (TernaryCondition*)expression;
		TernaryCondition* copy = arena->copy(ternaryCondition);
		if (ternaryCondition->condition)
			copy->condition = copyExpression(ternaryCondition->condition, arena);
		if (ternaryCondition->then)
			copy->then = copyExpression(ternaryCondition->then, arena);
		if (ternaryCondition->else_)
			copy->else_ = copyExpression(ternaryCondition->else_, arena);
		return copy;
	}

	SnekAssert(false);
	return nullptr;
}

static Statement* copyStatement(Statement* statement, Arena* arena)
{
	if (statement->type == NODE_BLOCK_STATEMENT)
	{
		BlockStatement* block = (BlockStatement*)statement;
		BlockStatement* copy = arena->copy(block);
		for (int i = 0; i < block->numStatements; i++)
		{
			if (block->statements[i])
				copy->statements[i] = copyStatement(block->statements[i], arena);
		}
		return copy;
	}
	else if (statement->type == NODE_IF)
	{
		If* if_ = (If*)statement;
		If* copy = arena->copy(if_);
		if (if_->condition)
			copy->condition = copyExpression(if_->condition, arena);
		if (if_->then)
			copy->then = copyStatement(if_->then, arena);
		if (if_->else_)
			copy->else_ = copyStatement(if_->else_, arena);
		return copy;
	}
	else if (statement->type == NODE_WHILE)
	{
		While* while_ = (While*)statement;
		While* copy = arena->copy(while_);
		if (while_->condition)
			copy->condition = copyExpression(while_->condition, arena);
		if (while_->then)
			copy->then = copyStatement(while_->then, arena);
		return copy;
	}
	else if (statement->type == NODE_FOR)
	{
		For* for_ = (For*)statement;
		For* copy = arena->copy(for_);
		if (for_->startValue)
			copy->startValue = copyExpression(for_->startValue, arena);
		if (for_->compareValue)
			copy->compareValue = copyExpression(for_->compareValue, arena);
		if (for_->body)
			copy->body = copyStatement(for_->body, arena);
		return copy;
	}
	else if (statement->type == NODE_RETURN)
	{
		Return* return_ = (Return*)statement;
		Return* copy = arena->copy(return_);
		if (return_->value)
			copy->value = copyExpression(return_->value, arena);
		return copy;
	}
	else if (statement->type == NODE_DEFER)
	{
		Defer* defer = (Defer*)statement;
		Defer* copy = arena->copy(defer);
		if (defer->body)
			copy->body = copyStatement(defer->body, arena);
		return copy;
	}
	else if (statement->type == NODE_VARIABLE_DECLARATION)
	{
		VariableDeclaration* variableDeclaration = (VariableDeclaration*)statement;
		VariableDeclaration* copy = arena->copy(variableDeclaration);
		if (variableDeclaration->variableType)
			copy->variableType = copyType(variableDeclaration->variableType, arena);
		for (int i = 0; i < variableDeclaration->numDeclarators; i++)
		{
			if (variableDeclaration->declarators[i].value)
				copy->declarators[i].value = copyExpression(variableDeclaration->declarators[i].value, arena);
		}
		return copy;
	}
	else if (statement->type == NODE_ASSIGNMENT)
	{
		Assignment* assignment = (Assignment*)statement;
		Assignment* copy = arena->copy(assignment);
		if (assignment->expression)
			copy->expression = copyExpression(assignment->expression, arena);
		if (assignment->value)
			copy->value = copyExpression(assignment->value, arena);
		return copy;
	}
	else if (statement->type == NODE_EXPRESSION_STATEMENT)
	{
		ExpressionStatement* expression = (ExpressionStatement*)statement;
		ExpressionStatement* copy = arena->copy(expression);
		if (expression->expression)
			copy->expression = copyExpression(expression->expression, arena);
		return copy;
	}

	SnekAssert(false);
	return nullptr;
}

Function* copyFunction(Function* function, Arena* arena)
{
	Function* copy = arena->copy(function);

	if (function->returnType)
	{
		copy->returnType = copyType(function->returnType, arena);
	}

	for (int i = 0; i < function->numParams; i++)
	{
		copy->params[i] = copyParameter(function->params[i], arena);
	}
	if (function->value)
	{
		copy->value = copyExpression(function->value, arena);
	}
	else
	{
		for (int i = 0; i < function->numStatements; i++)
		{
			copy->statements[i] = copyStatement(function->statements[i], arena);
		}
	}

	return copy;
}

void getLocalPathFromModuleName(char* path, StringView* parts, int numParts)
{
	path[0] = 0;
	for (int i = 0; i < numParts; i++)
	{
		strncat(path, parts[i].ptr, parts[i].length);
		if (i < numParts - 1)
			strcat(path, "/");
	}
	strcat(path, ".src");
}
