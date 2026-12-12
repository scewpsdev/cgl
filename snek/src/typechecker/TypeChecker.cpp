#include "TypeChecker.h"

#include "TypeSystem.h"
#include "File.h"

#include "parser/AST.h"
#include "parser/Diagnostics.h"
#include "parser/Lexer.h"

#include "utils/Arena.h"
#include "utils/ScratchBuffer.h"

#include <stdarg.h>
#include <math.h>
#include <ctype.h>
#include <errno.h>


static Scope* pushScope(TypeChecker* tc, Scope* scope = nullptr)
{
	if (!scope)
	{
		scope = tc->arena->alloc<Scope>();
		scope->parent = tc->currentScope;

		initSymbolTable(&scope->symbols, tc->arena);
	}

	SnekAssert(scope->parent != scope);
	tc->currentScope = scope;

	return scope;
}

static void popScope(TypeChecker* tc)
{
	tc->currentScope = tc->currentScope->parent;
}

void initTypeChecker(TypeChecker* tc, Arena* arena, ScratchBuffer* scratch, Diagnostics* diagnostics, TypeSystem* types, Scope* globalScope)
{
	*tc = {};

	tc->arena = arena;
	tc->scratch = scratch;
	tc->diagnostics = diagnostics;
	tc->types = types;

	tc->globalScope = globalScope;
	pushScope(tc, globalScope);
}

void destroyTypeChecker(TypeChecker* tc)
{
	popScope(tc);
}

static void getSourceLocation(TypeChecker* tc, Node* node, SourceLocation* start, SourceLocation* end)
{
	*start = getSourceLocation(tc->file, node->start);
	*end = getSourceLocation(tc->file, node->end);
}

static void getSourceLocation(TypeChecker* tc, StringView str, SourceLocation* start, SourceLocation* end)
{
	*start = getSourceLocation(tc->file, (int)(str.ptr - tc->file->src));
	*end = getSourceLocation(tc->file, (int)(str.ptr - tc->file->src) + str.length);
}

static void error(TypeChecker* tc, Node* node, const char* fmt, ...)
{
	if (!tc->diagnostics) return;

	SnekAssert(node->start >= 0 && node->end >= node->start);

	SourceLocation start, end;
	getSourceLocation(tc, node, &start, &end);

	va_list args;
	va_start(args, fmt);

	int length = vsnprintf(nullptr, 0, fmt, args);
	char* msg = (char*)tc->arena->alloc(length + 1);
	vsnprintf(msg, length + 1, fmt, args);

	va_end(args);

	logMessage(tc->diagnostics, msg, start.line, start.col, end.line, end.col, DIAGNOSTICS_ERROR);
}

static void error(TypeChecker* tc, StringView str, const char* fmt, ...)
{
	if (!tc->diagnostics) return;

	SourceLocation start, end;
	getSourceLocation(tc, str, &start, &end);

	va_list args;
	va_start(args, fmt);

	int length = vsnprintf(nullptr, 0, fmt, args);
	char* msg = (char*)tc->arena->alloc(length + 1);
	vsnprintf(msg, length + 1, fmt, args);

	va_end(args);

	logMessage(tc->diagnostics, msg, start.line, start.col, end.line, end.col, DIAGNOSTICS_ERROR);
}

template<typename T>
static T* copyFromScratchBuffer(TypeChecker* tc, int mark, int* outCount)
{
	T* nodes = nullptr;

	int count = tc->scratch->count<T>(mark);
	if (count > 0)
	{
		nodes = tc->arena->alloc<T>(count);
		memcpy(nodes, tc->scratch->memory + mark, count * sizeof(T));
	}

	*outCount = count;

	return nodes;
}

static int charToDigit(char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return 10 + c - 'a';
	if (c >= 'A' && c <= 'F') return 10 + c - 'A';
	return -1;
}

static uint64_t ipow(uint64_t n, int e)
{
	uint64_t result = 1;
	for (int i = 0; i < e; i++)
	{
		result *= n;
	}
	return result;
}

static uint64_t stringToIntConstant(TypeChecker* tc, Node* node, StringView str, bool* negative, int* outBase, Type** type)
{
	*negative = false;

	int i = 0;
	int base = 10;

	if (str[0] == '-')
	{
		*negative = true;
		i++;
	}

	if (str.length >= i + 2 && str[i] == '0')
	{
		if (tolower(str[i + 1]) == 'x')
		{
			base = 16;
			i += 2;
		}
		else if (tolower(str[i + 1]) == 'b')
		{
			base = 2;
			i += 2;
		}
		else if (tolower(str[i + 1]) == 'o')
		{
			base = 8;
			i += 2;
		}
	}

	uint64_t value = 0;
	int digitCount = 0;

	for (; i < str.length; i++)
	{
		char c = tolower(str[i]);

		if (c == '_') continue;
		else if (base == 10 && c == 'e')
		{
			i++;

			int exponent = 0;
			int exponentDigitCount = 0;
			for (; i < str.length; i++)
			{
				c = tolower(str[i]);
				int digit = charToDigit(c);
				if (digit != -1)
				{
					exponent = exponent * 10 + digit;
					exponentDigitCount++;
				}
				else
				{
					break;
				}
			}

			if (exponentDigitCount == 0)
			{
				error(tc, node, "Integer exponent suffix must be followed by atleast one digit");
			}

			value = value * ipow(10, exponent);
			break;
		}

		int digit = charToDigit(c);
		if (digit == -1 || digit >= base) break;

		digitCount++;

		if (*negative && value > (uint64_t)(INT64_MAX - digit) / base || value > (UINT64_MAX - digit) / base)
		{
			error(tc, node, "Integer overflow");
		}

		value = value * base + digit;
	}

	if (digitCount == 0)
	{
		error(tc, node, "Integer must have atleast one digit");
	}

	if (str.length - i == 2 && strncmp(&str[i], "i8", 2) == 0) *type = &tc->types->primitiveTypes[TYPE_INT8];
	else if (str.length - i == 3 && strncmp(&str[i], "i16", 3) == 0) *type = &tc->types->primitiveTypes[TYPE_INT16];
	else if (str.length - i == 3 && strncmp(&str[i], "i32", 3) == 0) *type = &tc->types->primitiveTypes[TYPE_INT32];
	else if (str.length - i == 3 && strncmp(&str[i], "i64", 3) == 0) *type = &tc->types->primitiveTypes[TYPE_INT64];
	else if (str.length - i == 2 && strncmp(&str[i], "u8", 2) == 0) *type = &tc->types->primitiveTypes[TYPE_UINT8];
	else if (str.length - i == 3 && strncmp(&str[i], "u16", 3) == 0) *type = &tc->types->primitiveTypes[TYPE_UINT16];
	else if (str.length - i == 3 && strncmp(&str[i], "u32", 3) == 0) *type = &tc->types->primitiveTypes[TYPE_UINT32];
	else if (str.length - i == 3 && strncmp(&str[i], "u64", 3) == 0) *type = &tc->types->primitiveTypes[TYPE_UINT64];
	else if (str.length - i == 1 && tolower(str[i]) == 'u') *type = &tc->types->primitiveTypes[TYPE_UINT32];
	else if (str.length - i != 0)
	{
		error(tc, CreateString(str.ptr + i, str.length - i), "Undefined integer constant suffix '%.*s'", str.length - i, str.ptr + i);
	}

	if (!*type)
	{
		if (*negative)
		{
			if (value <= INT32_MIN + 1) *type = &tc->types->primitiveTypes[TYPE_INT32];
			else *type = &tc->types->primitiveTypes[TYPE_INT64];
		}
		else
		{
			if (base == 10)
			{
				if (value <= INT32_MAX) *type = &tc->types->primitiveTypes[TYPE_INT32];
				else *type = &tc->types->primitiveTypes[TYPE_INT64];
			}
			else
			{
				if (value <= INT32_MAX) *type = &tc->types->primitiveTypes[TYPE_INT32];
				else if (value <= UINT32_MAX) *type = &tc->types->primitiveTypes[TYPE_UINT32];
				else if (value <= INT64_MAX) *type = &tc->types->primitiveTypes[TYPE_INT64];
				else *type = &tc->types->primitiveTypes[TYPE_UINT64];
			}
		}
	}

	*outBase = base;

	if ((*type)->typeKind == TYPE_INT8 && value > INT8_MAX)
	{
		error(tc, node, "Integer literal too large for 8-bit target");
	}
	else if ((*type)->typeKind == TYPE_INT16 && value > INT16_MAX)
	{
		error(tc, node, "Integer literal too large for 16-bit target");
	}
	else if ((*type)->typeKind == TYPE_INT32 && value > INT32_MAX)
	{
		error(tc, node, "Integer literal too large for 32-bit target");
	}
	else if ((*type)->typeKind == TYPE_INT64 && value > INT64_MAX)
	{
		error(tc, node, "Integer literal too large for 64-bit target");
	}
	else if ((*type)->typeKind == TYPE_UINT8 && value > UINT8_MAX)
	{
		error(tc, node, "Integer literal too large for unsigned 8-bit target");
	}
	else if ((*type)->typeKind == TYPE_UINT16 && value > UINT16_MAX)
	{
		error(tc, node, "Integer literal too large for unsigned 16-bit target");
	}
	else if ((*type)->typeKind == TYPE_UINT32 && value > UINT32_MAX)
	{
		error(tc, node, "Integer literal too large for unsigned 32-bit target");
	}
	else if ((*type)->typeKind == TYPE_UINT64 && value > UINT64_MAX)
	{
		// should never be triggered, since integer overflow happens before that
		error(tc, node, "Integer literal too large for unsigned 64-bit target");
		SnekAssert(false);
	}

	return value;
}

static double stringToFloatConstant(TypeChecker* tc, Node* node, StringView str, Type** type)
{
	int length = str.length;
	if (str.length > 3 && strncmp(str.ptr + str.length - 3, "f32", 3) == 0)
	{
		*type = &tc->types->primitiveTypes[TYPE_FLOAT];
		length -= 3;
	}
	else if (str.length > 3 && strncmp(str.ptr + str.length - 3, "f64", 3) == 0)
	{
		*type = &tc->types->primitiveTypes[TYPE_DOUBLE];
		length -= 3;
	}
	else if (str.length > 1 && (str[str.length - 1] == 'f' || str[str.length - 1] == 'F'))
	{
		*type = &tc->types->primitiveTypes[TYPE_FLOAT];
		length -= 1;
	}

	if (!*type)
	{
		*type = &tc->types->primitiveTypes[TYPE_DOUBLE];
	}

	char buffer[256];
	int numDigits = 0;
	for (int i = 0; i < length; i++)
	{
		if (i >= 256)
		{
			error(tc, node, "Float literal exceeds maximum of 255 characters");
			return 0.0;
		}

		char c = str[i];
		if (c == '_') continue;
		buffer[numDigits++] = c;
	}
	buffer[numDigits] = 0;

	char* endPtr = nullptr;
	errno = 0;
	double value = strtod(buffer, &endPtr);

	if (endPtr != buffer + numDigits)
	{
		error(tc, node, "Invalid float literal syntax");
		return 0.0;
	}
	else if (errno == ERANGE)
	{
		error(tc, node, "Float literal overflow");
		return 0.0;
	}

	if (*type == &tc->types->primitiveTypes[TYPE_FLOAT])
	{
		float f = (float)value;
		if (isinf(f) && !isinf(value))
		{
			error(tc, node, "Float literal overflow for 32-bit target");
			return 0.0;
		}
	}

	return value;
}

static Type* resolveType(TypeChecker* tc, TypeNode* type);
static Type* resolveExpression(TypeChecker* tc, Expression* expression, Type* expectedType = nullptr);
static Type* resolveField(TypeChecker* tc, Field* field);
static Type* resolveParameter(TypeChecker* tc, Parameter* parameter);
static Symbol* resolveSymbol(TypeChecker* tc, StringView identifier, SymbolType symbolType = SYMBOL_NULL);

static SymbolHandle getSymbolHandle(TypeChecker* tc, Symbol* symbol)
{
	SymbolHandle handle = {};
	handle.file = symbol->file;
	handle.symbol = symbol->key;
	handle.type = symbol->type;
	return handle;
}

void symbolCollection(TypeChecker* tc, File* file)
{
	tc->file = file;

	AST* ast = &file->ast;

	ast->fileScope = pushScope(tc);

	ast->structs = tc->arena->alloc<Struct*>(ast->numStructs);
	ast->enums = tc->arena->alloc<Enum*>(ast->numEnums);
	ast->unions = tc->arena->alloc<Union*>(ast->numUnions);
	ast->typedefs = tc->arena->alloc<Typedef*>(ast->numTypedefs);
	ast->functions = tc->arena->alloc<Function*>(ast->numFunctions);
	ast->macros = tc->arena->alloc<Macro*>(ast->numMacros);
	ast->globalVariables = tc->arena->alloc<GlobalVariable*>(ast->numGlobalVariables);
	ast->imports = tc->arena->alloc<Import*>(ast->numImports);

	int numStructs = 0;
	int numEnums = 0;
	int numUnions = 0;
	int numTypedefs = 0;
	int numFunctions = 0;
	int numMacros = 0;
	int numGlobalVariables = 0;
	int numImports = 0;

	for (int i = 0; i < ast->numDeclarations; i++)
	{
		Node* declaration = ast->declarations[i];

		StringView identifier = {};
		if (declaration->type == NODE_STRUCT)
		{
			Struct* struct_ = &declaration->struct_;

			if (struct_->name.length)
			{
				if (!struct_->isGeneric)
					struct_->structType = createNamedStructType(file, struct_->name, struct_);
				struct_->symbol = insertSymbol(&tc->currentScope->symbols, struct_->name, SYMBOL_TYPE, declaration, file->handle);
			}

			ast->structs[numStructs++] = struct_;
		}
		else if (declaration->type == NODE_UNION)
		{
			Union* union_ = &declaration->union_;

			union_->unionType = createNamedUnionType(file, union_->name, union_);
			union_->symbol = insertSymbol(&tc->currentScope->symbols, union_->name, SYMBOL_TYPE, declaration, file->handle);

			ast->unions[numUnions++] = union_;
		}
		else if (declaration->type == NODE_ENUM)
		{
			Enum* enum_ = &declaration->enum_;

			Type* valueType = &tc->types->primitiveTypes[TYPE_INT32];
			if (enum_->valueType)
			{
				valueType = resolveType(tc, enum_->valueType);

				if (!isIntegerType(valueType))
				{
					error(tc, (Node*)enum_->valueType, "Enum type must be an integer");
				}
			}

			int lastWithValue = -1;
			for (int j = 0; j < enum_->numValues; j++)
			{
				EnumValue* enumValue = enum_->values[j];
				if (enumValue->value)
				{
					resolveExpression(tc, enumValue->value, valueType);
					if (!isConstant(tc->globalScope, enumValue->value))
					{
						error(tc, (Node*)enumValue->value, "Enum value must be constant");
					}
					else
					{
						constantFold(tc->globalScope, enumValue->value, &enumValue->intValue);
					}

					lastWithValue = j;
				}
				else
				{
					if (lastWithValue != -1)
					{
						int64_t previousValue = enum_->values[lastWithValue]->intValue;
						enumValue->intValue = previousValue + (j - lastWithValue);
					}
					else
					{
						enumValue->intValue = j;
					}
				}
			}

			enum_->enumType = createEnumType(file, enum_->name, valueType, enum_);
			enum_->symbol = insertSymbol(&tc->currentScope->symbols, enum_->name, SYMBOL_TYPE, declaration, file->handle);

			ast->enums[numEnums++] = enum_;
		}
		else if (declaration->type == NODE_TYPEDEF)
		{
			Typedef* typedef_ = &declaration->typedef_;

			typedef_->aliasType = createAliasType(file, typedef_->name, typedef_);
			typedef_->symbol = insertSymbol(&tc->currentScope->symbols, typedef_->name, SYMBOL_TYPE, declaration, file->handle);

			ast->typedefs[numTypedefs++] = typedef_;
		}
		else if (declaration->type == NODE_FUNCTION)
		{
			Function* function = &declaration->function;

			function->symbol = insertSymbol(&tc->globalScope->symbols, declaration->function.name, SYMBOL_FUNCTION_SET, declaration, file->handle);

			ast->functions[numFunctions++] = &declaration->function;
		}
		else if (declaration->type == NODE_GLOBAL_VARIABLE)
		{
			for (int i = 0; i < declaration->globalVariable.numDeclarators; i++)
			{
				declaration->globalVariable.declarators[i].symbol = insertSymbol(&tc->currentScope->symbols, declaration->globalVariable.declarators[i].name, SYMBOL_VARIABLE, declaration, file->handle);
			}
			ast->globalVariables[numGlobalVariables++] = &declaration->globalVariable;
		}
		else if (declaration->type == NODE_MACRO)
		{
			insertSymbol(&tc->currentScope->symbols, declaration->macro.name, SYMBOL_MACRO, declaration, file->handle);
			ast->macros[numMacros++] = &declaration->macro;
		}
		else if (declaration->type == NODE_IMPORT)
		{
			ast->imports[numImports++] = &declaration->import;
		}
	}

	SnekAssert(numStructs == ast->numStructs);
	SnekAssert(numEnums == ast->numEnums);
	SnekAssert(numUnions == ast->numUnions);
	SnekAssert(numTypedefs == ast->numTypedefs);
	SnekAssert(numFunctions == ast->numFunctions);
	SnekAssert(numMacros == ast->numMacros);
	SnekAssert(numGlobalVariables == ast->numGlobalVariables);
	SnekAssert(numImports == ast->numImports);

	popScope(tc);
}

static void resolveStructType(TypeChecker* tc, Type* structType, Struct* struct_);
static Type* resolveFunctionType(TypeChecker* tc, Function* function, File* file);

static Type* instantiateGenericType(TypeChecker* tc, Struct* struct_, Type** genericArgs, int numGenericArgs)
{
	Scope* genericScope = pushScope(tc);

	for (int i = 0; i < numGenericArgs; i++)
	{
		Symbol* symbol = insertSymbol(&genericScope->symbols, struct_->genericArgs[i]->name, SYMBOL_TYPE, (Node*)struct_->genericArgs[i], tc->file->handle);
		symbol->genericArgValue = genericArgs[i];
	}

	Type* structType = getGenericStructInstance(tc->file, struct_->name, struct_, true, genericArgs, numGenericArgs);
	resolveStructType(tc, structType, struct_);

	popScope(tc);

	return structType;
}

static Type* getGenericFunctionType(TypeChecker* tc, Function* function, Type** genericArgs, int numGenericArgs)
{
	// todo cache the type using generic args hash

	Scope* genericScope = pushScope(tc);

	for (int i = 0; i < numGenericArgs; i++)
	{
		Symbol* symbol = insertSymbol(&genericScope->symbols, function->genericArgs[i]->name, SYMBOL_TYPE, (Node*)function->genericArgs[i], tc->file->handle);
		symbol->genericArgValue = genericArgs[i];
	}

	Type* functionType = resolveFunctionType(tc, function, tc->file);
	// Type* functionType = getGenericFunctionType(tc, function, tc->file);

	popScope(tc);

	return functionType;
}

static Type* resolveType(TypeChecker* tc, TypeNode* type)
{
	if (type->type == NODE_ERROR_TYPE)
	{
		return type->inferredType = &tc->types->errorType;
	}
	else if (type->type == NODE_PRIMITIVE_TYPE)
	{
		type->inferredType = &tc->types->primitiveTypes[type->typeKind];
		SnekAssert(type->inferredType->typeKind == type->typeKind);
		return type->inferredType;
	}
	else if (type->type == NODE_NAMED_TYPE)
	{
		NamedType* namedType = (NamedType*)type;

		Symbol* symbol = resolveSymbol(tc, namedType->name, SYMBOL_TYPE);

		if (symbol && symbol->type == SYMBOL_TYPE)
		{
			if (symbol->file == tc->file->handle)
				namedType->symbol = symbol;
			namedType->symbolHandle = getSymbolHandle(tc, symbol);

			Node* node = symbol->declaration;
			if (node->type == NODE_STRUCT)
			{
				Struct* struct_ = &node->struct_;
				if (struct_->isGeneric)
				{
					if (!namedType->isGeneric)
					{
						error(tc, (Node*)namedType, "Can't use type '%.*s' without generic type arguments", namedType->name.length, namedType->name.ptr);
						return type->inferredType = getErrorType(tc->types);
					}

					if (struct_->numGenericArgs != namedType->numGenericArgs)
					{
						error(tc, (Node*)namedType, "Incorrect number of generic type arguments (%d) for type '%.*s', should be %d", namedType->numGenericArgs, namedType->name.length, namedType->name.ptr, struct_->numGenericArgs);
						return type->inferredType = getErrorType(tc->types);
					}

					int mark = tc->scratch->mark();
					for (int i = 0; i < namedType->numGenericArgs; i++)
					{
						Type* genericArg = resolveType(tc, namedType->genericArgs[i]);
						tc->scratch->add(genericArg);
					}

					int numGenericArgs;
					Type** genericArgs = copyFromScratchBuffer<Type*>(tc, mark, &numGenericArgs);

					Type* genericInstance = instantiateGenericType(tc, struct_, genericArgs, numGenericArgs);

					tc->scratch->release(mark);

					return type->inferredType = genericInstance;
				}
				else
				{
					return type->inferredType = struct_->structType;
				}
			}
			else if (node->type == NODE_UNION)
			{
				Union* union_ = &node->union_;
				return type->inferredType = union_->unionType;
			}
			else if (node->type == NODE_ENUM)
			{
				Enum* enum_ = &node->enum_;
				return type->inferredType = enum_->enumType;
			}
			else if (node->type == NODE_TYPEDEF)
			{
				Typedef* typedef_ = &node->typedef_;
				return type->inferredType = typedef_->aliasType;
			}
			else if (node->type == NODE_GENERIC_TYPE_ARGUMENT)
			{
				GenericTypeArgument* genericArg = &node->genericArg;
				return type->inferredType = symbol->genericArgValue;
			}
			else
			{
				SnekAssert(false);
			}
		}
		else
		{
			error(tc, (Node*)type, "Undefined typename '%.*s'", namedType->name.length, namedType->name.ptr);
			return type->inferredType = &tc->types->errorType;
		}
	}
	else if (type->type == NODE_STRUCT_TYPE)
	{
		StructType* structType = (StructType*)type;

		int mark = tc->scratch->mark();

		for (int i = 0; i < structType->numFields; i++)
		{
			if (structType->fields[i])
			{
				resolveField(tc, structType->fields[i]);
				for (int j = 0; j < structType->fields[i]->numDeclarators; j++)
					tc->scratch->add(structType->fields[i]->variableType->inferredType);
			}
			else
			{
				tc->scratch->add(getErrorType(tc->types));
			}
		}

		Type** fieldTypes = tc->scratch->getData<Type*>(mark);

		int mark2 = tc->scratch->mark();

		for (int i = 0; i < structType->numFields; i++)
		{
			if (structType->fields[i])
			{
				for (int j = 0; j < structType->fields[i]->numDeclarators; j++)
				{
					if (structType->fields[i]->declarators[j].name.length)
						tc->scratch->add(structType->fields[i]->declarators[j].name);
					else
						tc->scratch->add(getErrorType(tc->types));
				}
			}
			else
			{
				tc->scratch->add(getErrorType(tc->types));
			}
		}

		StringView* fieldNames = tc->scratch->getData<StringView>(mark2);

		type->inferredType = getAnonymousStructType(tc->types, structType->numFields, fieldTypes, fieldNames, tc->file);

		tc->scratch->release(mark);

		return type->inferredType;
	}
	else if (type->type == NODE_UNION_TYPE)
	{
		UnionType* unionType = (UnionType*)type;

		int mark = tc->scratch->mark();

		for (int i = 0; i < unionType->numFields; i++)
		{
			if (unionType->fields[i])
			{
				resolveField(tc, unionType->fields[i]);
				if (unionType->fields[i]->numDeclarators)
				{
					for (int j = 0; j < unionType->fields[i]->numDeclarators; j++)
						tc->scratch->add(unionType->fields[i]->variableType->inferredType);
				}
				else
				{
					tc->scratch->add(unionType->fields[i]->variableType->inferredType);
				}
			}
			else
			{
				tc->scratch->add(getErrorType(tc->types));
			}
		}

		Type** fieldTypes = tc->scratch->getData<Type*>(mark);

		int mark2 = tc->scratch->mark();

		for (int i = 0; i < unionType->numFields; i++)
		{
			if (unionType->fields[i])
			{
				if (unionType->fields[i]->numDeclarators)
				{
					for (int j = 0; j < unionType->fields[i]->numDeclarators; j++)
					{
						if (unionType->fields[i]->declarators[j].name.length)
							tc->scratch->add(unionType->fields[i]->declarators[j].name);
						else
							tc->scratch->add(CreateString(""));
					}
				}
				else
				{
					tc->scratch->add(CreateString(""));
				}
			}
			else
			{
				tc->scratch->add(CreateString(""));
			}
		}

		StringView* fieldNames = tc->scratch->getData<StringView>(mark2);

		type->inferredType = getAnonymousUnionType(tc->types, tc->scratch->count<StringView>(mark2), fieldTypes, fieldNames, tc->file);

		tc->scratch->release(mark);

		return type->inferredType;
	}
	else if (type->type == NODE_POINTER_TYPE)
	{
		PointerType* pointerType = (PointerType*)type;

		Type* elementType = nullptr;
		if (pointerType->elementType)
		{
			resolveType(tc, pointerType->elementType);
			elementType = pointerType->elementType->inferredType;
		}
		else
		{
			elementType = &tc->types->errorType;
		}

		return type->inferredType = getPointerType(tc->types, elementType, tc->file);
	}
	else if (type->type == NODE_OPTIONAL_TYPE)
	{
		OptionalType* optionalType = (OptionalType*)type;

		Type* elementType = nullptr;
		if (optionalType->elementType)
		{
			resolveType(tc, optionalType->elementType);
			elementType = optionalType->elementType->inferredType;
		}
		else
		{
			elementType = &tc->types->errorType;
		}

		return type->inferredType = getOptionalType(tc->types, elementType, tc->file);
	}
	else if (type->type == NODE_REFERENCE_TYPE)
	{
		ReferenceType* referenceType = (ReferenceType*)type;

		Type* elementType = nullptr;
		if (referenceType->elementType)
		{
			resolveType(tc, referenceType->elementType);
			elementType = referenceType->elementType->inferredType;
		}
		else
		{
			elementType = &tc->types->errorType;
		}

		return type->inferredType = getReferenceType(tc->types, elementType, tc->file);
	}
	else if (type->type == NODE_FUNCTION_TYPE)
	{
		FunctionType* functionType = (FunctionType*)type;

		bool variadic = false;

		int mark = tc->scratch->mark();

		for (int j = 0; j < functionType->numParams; j++)
		{
			if (functionType->params[j])
			{
				Type* paramType = resolveParameter(tc, functionType->params[j]);
				tc->scratch->add(paramType);

				if (functionType->params[j]->variadic)
				{
					if (j == functionType->numParams - 1)
						variadic = true;
					else
					{
						error(tc, (Node*)functionType->params[j], "Only the last parameter can be declared as variadic");
					}
				}
			}
			else
			{
				tc->scratch->add(getErrorType(tc->types));
			}
		}

		Type* returnType = nullptr;
		if (functionType->returnType)
		{
			resolveType(tc, functionType->returnType);
			returnType = functionType->returnType->inferredType;
		}

		type->inferredType = getFunctionType(tc->types, returnType, functionType->numParams, tc->scratch->getData<Type*>(mark), variadic, tc->file);

		tc->scratch->release(mark);

		return type->inferredType;
	}
	else if (type->type == NODE_TUPLE_TYPE)
	{
		TupleType* tupleType = (TupleType*)type;

		int mark = tc->scratch->mark();

		for (int i = 0; i < tupleType->numElementTypes; i++)
		{
			if (tupleType->elementTypes[i])
			{
				resolveType(tc, tupleType->elementTypes[i]);
				tc->scratch->add(tupleType->elementTypes[i]->inferredType);
			}
			else
			{
				tc->scratch->add(getErrorType(tc->types));
			}
		}

		Type** elementTypes = tc->scratch->getData<Type*>(mark);
		type->inferredType = getAnonymousStructType(tc->types, tupleType->numElementTypes, elementTypes, nullptr, tc->file);

		tc->scratch->release(mark);

		return type->inferredType;
	}
	else if (type->type == NODE_ARRAY_TYPE)
	{
		ArrayType* arrayType = (ArrayType*)type;

		Type* elementType = nullptr;
		if (arrayType->elementType)
		{
			resolveType(tc, arrayType->elementType);
			elementType = arrayType->elementType->inferredType;
		}
		else
		{
			elementType = &tc->types->errorType;
		}

		int64_t size = 0;
		if (arrayType->size)
		{
			resolveExpression(tc, arrayType->size);

			if (isConstant(tc->globalScope, arrayType->size) && (isIntegerType(arrayType->size->inferredType) || arrayType->size->inferredType->typeKind == TYPE_ENUM && isIntegerType(arrayType->size->inferredType->enum_.valueType)) && constantFold(tc->globalScope, arrayType->size, &size))
			{
				if (size < 0)
				{
					error(tc, (Node*)arrayType->size, "Array size cannot be negative");
				}
			}
			else
			{
				error(tc, (Node*)arrayType->size, "Array size must be a constant expression");
			}
		}

		return type->inferredType = getArrayType(tc->types, elementType, size, tc->file);
	}

	SnekAssert(false);
	return type->inferredType = &tc->types->errorType;
}

static Symbol* resolveSymbol(TypeChecker* tc, StringView identifier, SymbolType symbolType)
{
	Scope* scope = tc->currentScope;
	SnekAssert(scope->parent != scope);
	while (scope)
	{
		if (symbolType)
		{
			if (Symbol* symbol = lookupSymbol(&scope->symbols, identifier, symbolType))
				return symbol;
		}
		else
		{
			if (Symbol* symbol = lookupSymbol(&scope->symbols, identifier, SYMBOL_FUNCTION_SET))
				return symbol;
			if (Symbol* symbol = lookupSymbol(&scope->symbols, identifier, SYMBOL_VARIABLE))
				return symbol;
			if (Symbol* symbol = lookupSymbol(&scope->symbols, identifier, SYMBOL_TYPE))
				return symbol;
		}
		scope = scope->parent;
	}

	for (int i = 0; i < tc->file->dependencies.size; i++)
	{
		FileHandle dependency = tc->file->dependencies[i];
		if (File* file = getFileFromHandle(dependency))
		{
			if (symbolType)
			{
				if (Symbol* symbol = lookupSymbol(&file->ast.fileScope->symbols, identifier, symbolType))
					return symbol;
			}
			else
			{
				if (Symbol* symbol = lookupSymbol(&file->ast.fileScope->symbols, identifier, SYMBOL_FUNCTION_SET))
					return symbol;
				if (Symbol* symbol = lookupSymbol(&file->ast.fileScope->symbols, identifier, SYMBOL_VARIABLE))
					return symbol;
				if (Symbol* symbol = lookupSymbol(&file->ast.fileScope->symbols, identifier, SYMBOL_TYPE))
					return symbol;
			}
		}
	}

	return nullptr;
}

static int getNumericRank(Type* type)
{
	if (type->typeKind == TYPE_DOUBLE) return 100;
	if (type->typeKind == TYPE_FLOAT) return 90;
	if (type->typeKind == TYPE_UINT64) return 80;
	if (type->typeKind == TYPE_INT64) return 70;
	if (type->typeKind == TYPE_UINT32) return 60;
	if (type->typeKind == TYPE_INT32) return 50;
	if (type->typeKind == TYPE_UINT16) return 40;
	if (type->typeKind == TYPE_INT16) return 30;
	if (type->typeKind == TYPE_UINT8) return 20;
	if (type->typeKind == TYPE_INT8) return 10;
	return 0;
}

static Type* getCommonNumericType(Type* a, Type* b)
{
	if (compareTypes(a, b))
		return a;

	int rankA = getNumericRank(a);
	int rankB = getNumericRank(b);

	if (rankA == 0 || rankB == 0)
		return nullptr;

	return rankA > rankB ? a : b;
}

static void insertImplicitCast(TypeChecker* tc, Expression** node, Type* type)
{
	Expression* value = *node;

	Cast* cast = tc->arena->alloc<Cast>();
	initNode((Node*)cast, NODE_CAST, value->start);
	cast->expression = value;
	cast->targetType = nullptr;
	cast->inferredType = type;
	cast->implicit = true;
	cast->end = value->end;

	*node = cast;
}

static Type* typeCheckArithmeticOperator(TypeChecker* tc, uint8_t op, Type* left, Type* right, Expression* expression, Type* expectedType, Expression** leftNode, Expression** rightNode)
{
	if (op == OPERATOR_ADD || op == OPERATOR_SUBTRACT)
	{
		if (left->typeKind == TYPE_POINTER && isIntegerType(right))
		{
			insertImplicitCast(tc, rightNode, &tc->types->primitiveTypes[TYPE_INT64]);
			return left;
		}
		if (op == OPERATOR_SUBTRACT && left->typeKind == TYPE_POINTER && right->typeKind == TYPE_POINTER)
		{
			if (left != right)
			{
				error(tc, (Node*)expression, "Cannot subtract pointers of different types");
				return &tc->types->errorType;
			}
			return &tc->types->primitiveTypes[TYPE_INT64];
		}
	}

	Type* commonType = getCommonNumericType(left, right);
	if (!commonType)
	{
		error(tc, (Node*)expression, "Invalid operands to binary arithmetic operator");
		return &tc->types->errorType;
	}

	if (isFloatingPointType(commonType) && expectedType && isFloatingPointType(expectedType))
	{
		commonType = expectedType;
	}

	if (left != commonType)
	{
		if (leftNode)
			insertImplicitCast(tc, leftNode, commonType);
		else
		{
			error(tc, (Node*)expression, "Cannot assign value of type '%.*s' to variable of type '%.*s' without an explicit narrowing cast", commonType->name.length, commonType->name.ptr, left->name.length, left->name.ptr);
		}
	}
	if (right != commonType)
	{
		insertImplicitCast(tc, rightNode, commonType);
	}

	return commonType;
}

static Type* typeCheckComparisonOperator(TypeChecker* tc, BinaryOperator* expression, Type* left, Type* right)
{
	Type* commonType = nullptr;

	if (left == right)
		commonType = left;
	else if (left->typeKind == TYPE_POINTER && right->typeKind == TYPE_POINTER)
		commonType = left;
	else
	{
		commonType = getCommonNumericType(left, right);
	}

	if (!commonType)
	{
		error(tc, (Node*)expression, "Cannot compare incompatible types '%.*s' and '%.*s'", left->name.length, left->name.ptr, right->name.length, right->name.ptr);
		return &tc->types->errorType;
	}

	if (left != commonType)
		insertImplicitCast(tc, &expression->left, commonType);
	if (right != commonType)
		insertImplicitCast(tc, &expression->right, commonType);

	return &tc->types->primitiveTypes[TYPE_BOOL];
}

static Type* typeCheckBitwiseOperator(TypeChecker* tc, BinaryOperator* expression, Type* left, Type* right)
{
	if (!isIntegerType(left) || !isIntegerType(right))
	{
		error(tc, (Node*)(!isIntegerType(left) ? expression->left : expression->right), "Operand of bitwise operator must be of integer type");
		return &tc->types->errorType;
	}

	if (expression->op == OPERATOR_BITSHIFT_LEFT || expression->op == OPERATOR_BITSHIFT_RIGHT)
		return left;

	Type* commonType = getCommonNumericType(left, right);

	if (left != commonType)
		insertImplicitCast(tc, &expression->left, commonType);
	if (right != commonType)
		insertImplicitCast(tc, &expression->right, commonType);

	return commonType;
}

static Type* typeCheckLogicalOperator(TypeChecker* tc, BinaryOperator* expression, Type* left, Type* right)
{
	if (!isTruthyType(left) || !isTruthyType(right))
	{
		error(tc, (Node*)(!isTruthyType(left) ? expression->left : expression->right), "Operand of logical operator must be bool or scalar");
		return &tc->types->errorType;
	}

	if (left->typeKind != TYPE_BOOL)
		insertImplicitCast(tc, &expression->left, &tc->types->primitiveTypes[TYPE_BOOL]);
	if (right->typeKind != TYPE_BOOL)
		insertImplicitCast(tc, &expression->right, &tc->types->primitiveTypes[TYPE_BOOL]);

	return &tc->types->primitiveTypes[TYPE_BOOL];
}

Type* unwrapType(Type* type)
{
	if (type->typeKind == TYPE_ENUM)
		return unwrapType(type->enum_.valueType);
	if (type->typeKind == TYPE_ALIAS)
		return unwrapType(type->alias.valueType);
	return type;
}

static bool isCastLegal(Type* expressionType, Type* targetType)
{
	expressionType = unwrapType(expressionType);
	targetType = unwrapType(targetType);

	if (compareTypes(expressionType, targetType))
		return true;

	if (isNumericType(expressionType) && isNumericType(targetType))
		return true;

	if (expressionType->typeKind == TYPE_POINTER && targetType->typeKind == TYPE_POINTER)
		return true;

	if (expressionType->typeKind == TYPE_FUNCTION && targetType->typeKind == TYPE_FUNCTION)
		return true;

	if (expressionType->typeKind == TYPE_POINTER && isIntegerType(targetType))
		return true;
	if (isIntegerType(expressionType) && targetType->typeKind == TYPE_POINTER)
		return true;

	if (expressionType->typeKind == TYPE_ANY || targetType->typeKind == TYPE_ANY)
		return true;

	return false;
}

static bool canCoerceType(TypeChecker* tc, Expression* arg, Type* targetType)
{
	if (arg->type == NODE_INT_LITERAL && isIntegerType(targetType))
	{
		IntLiteral* intLiteral = (IntLiteral*)arg;
		if (intLiteral->negative && isUnsignedType(targetType))
			return false;
		return true;
	}
	if (arg->type == NODE_INT_LITERAL && isFloatingPointType(targetType))
		return true;
	if (arg->type == NODE_FLOAT_LITERAL && isFloatingPointType(targetType))
		return true;
	if (arg->type == NODE_STRING_LITERAL && (targetType->typeKind == TYPE_STRING || targetType->typeKind == TYPE_POINTER && targetType->pointer.elementType->typeKind == TYPE_INT8))
		return true;
	if (arg->type == NODE_NULL_LITERAL && targetType->typeKind == TYPE_POINTER)
		return true;
	if (arg->type == NODE_EXPRESSION_LIST && targetType->typeKind == TYPE_STRUCT && ((ExpressionList*)arg)->numValues == targetType->struct_.numFields)
		return true;
	if (arg->type == NODE_ARRAY_INITIALIZER && targetType->typeKind == TYPE_ARRAY && isConstant(tc->globalScope, arg) && (targetType->array.size == 0 || targetType->array.size == ((ArrayInitializer*)arg)->numValues))
		return true;
	return false;
}

static bool isAssignable(TypeChecker* tc, Type* expressionType, bool expressionLValue, Type* targetType, Expression** ref)
{
	if (compareTypes(expressionType, targetType))
		return true;

	if (ref && *ref && canCoerceType(tc, *ref, targetType))
		return true;

	if (isNumericType(expressionType) && isNumericType(targetType))
	{
		if (getNumericRank(expressionType) <= getNumericRank(targetType))
		{
			if (isUnsignedType(expressionType) == isUnsignedType(targetType) || isIntegerType(expressionType) && isIntegerType(targetType))
			{
				if (ref)
					insertImplicitCast(tc, ref, targetType);
				return true;
			}
			else
			{
				return false;
			}
		}
		else
		{
			return false;
		}
	}

	if (expressionType->typeKind == TYPE_POINTER && targetType->typeKind == TYPE_POINTER)
	{
		Type* elementType1 = expressionType->pointer.elementType;
		Type* elementType2 = targetType->pointer.elementType;
		elementType1 = unwrapType(elementType1);
		elementType2 = unwrapType(elementType2);

		if (elementType2->typeKind == TYPE_VOID || compareTypes(elementType1, elementType2))
		{
			if (ref)
				insertImplicitCast(tc, ref, targetType);
			return true;
		}
		else
		{
			return false;
		}
	}

	if (targetType->typeKind == TYPE_REFERENCE)
	{
		return isAssignable(tc, expressionType, false, targetType->reference.elementType, ref);
	}

	if (expressionType->typeKind == TYPE_ARRAY && targetType->typeKind == TYPE_ARRAY)
	{
		Type* elementType1 = expressionType->array.elementType;
		Type* elementType2 = targetType->array.elementType;
		if (expressionType->array.size != 0 && targetType->array.size == 0 && compareTypes(elementType1, elementType2))
		{
			if (ref) insertImplicitCast(tc, ref, targetType);
			return true;
		}
	}

	if (targetType->typeKind == TYPE_ANY)
	{
		if (ref)
			insertImplicitCast(tc, ref, targetType);
		return true;
	}

	if (targetType->typeKind == TYPE_ALIAS)
	{
		Type* unwrappedType = unwrapType(targetType);

		if (isAssignable(tc, expressionType, expressionLValue, unwrappedType, ref))
		{
			if (ref)
				insertImplicitCast(tc, ref, targetType);
			return true;
		}
		else
		{
			return false;
		}
	}

	return false;
}

OperatorType assignmentOperatorToBinary(OperatorType op)
{
	switch (op)
	{
	case (OPERATOR_ADD_ASSIGN): return OPERATOR_ADD;
	case (OPERATOR_SUBTRACT_ASSIGN): return OPERATOR_SUBTRACT;
	case (OPERATOR_MULTIPLY_ASSIGN): return OPERATOR_MULTIPLY;
	case (OPERATOR_DIVIDE_ASSIGN): return OPERATOR_DIVIDE;
	case (OPERATOR_MODULO_ASSIGN): return OPERATOR_MODULO;
	case (OPERATOR_BITSHIFT_LEFT_ASSIGN): return OPERATOR_BITSHIFT_LEFT;
	case (OPERATOR_BITSHIFT_RIGHT_ASSIGN): return OPERATOR_BITSHIFT_RIGHT;
	case (OPERATOR_BITWISE_AND_ASSIGN): return OPERATOR_BITWISE_AND;
	case (OPERATOR_BITWISE_XOR_ASSIGN): return OPERATOR_BITWISE_XOR;
	case (OPERATOR_BITWISE_OR_ASSIGN): return OPERATOR_BITWISE_OR;
	case (OPERATOR_LOGICAL_AND_ASSIGN): return OPERATOR_LOGICAL_AND;
	case (OPERATOR_LOGICAL_OR_ASSIGN): return OPERATOR_LOGICAL_OR;
	default:
		SnekAssert(false);
		return OPERATOR_NULL;
	}
}

static int argScore(TypeChecker* tc, Type* argType, Type* paramType, Expression* arg)
{
	if (compareTypes(argType, paramType))
		return 0;
	else if (canCoerceType(tc, arg, paramType))
	{
		if (isIntegerType(argType) && isIntegerType(paramType) && isUnsignedType(argType) == isUnsignedType(paramType))
			return 1;
		return 2;
	}
	else if (isAssignable(tc, argType, isLValue(tc->globalScope, arg), paramType, nullptr))
	{
		if (isIntegerType(argType) && isIntegerType(paramType) && isUnsignedType(argType) == isUnsignedType(paramType))
			return 3;
		return 4;
	}
	return 999;
}

static Type* getFunctionParamType(Type* functionType, int idx)
{
	Type* paramType = idx < functionType->function.numParams ? functionType->function.paramTypes[idx] : nullptr;
	if (functionType->function.variadic)
	{
		Type* variadicType = functionType->function.paramTypes[functionType->function.numParams - 1];
		SnekAssert(variadicType->typeKind == TYPE_ARRAY);
		paramType = variadicType->array.elementType;
	}
	return paramType;
}

static void resolveStatement(TypeChecker* tc, Statement* statement);

static Function* instantiateGenericFunction(TypeChecker* tc, Function* function, Type** genericArgs, int numGenericArgs)
{
	Function* copy = copyFunction(function, tc->arena);
	resetFunction(copy);
	copy->isGeneric = false;
	copy->genericInstances = {};
	copy->functionType = nullptr;
	copy->mangledName = {};
	copy->symbol = nullptr;
	copy->scope = nullptr;

	Function* lastFunction = tc->currentFunction;
	tc->currentFunction = copy;

	Scope* lastScope = tc->currentScope;
	copy->scope = pushScope(tc);
	copy->scope->parent = tc->file->ast.fileScope;

	for (int i = 0; i < numGenericArgs; i++)
	{
		Symbol* symbol = insertSymbol(&copy->scope->symbols, function->genericArgs[i]->name, SYMBOL_TYPE, (Node*)function->genericArgs[i], tc->file->handle);
		symbol->genericArgValue = genericArgs[i];
	}

	Type* functionType = getGenericFunctionType(tc, function, genericArgs, numGenericArgs);

	copy->functionType = functionType;
	copy->mangledName = mangleFunctionName(tc->types, function->name, functionType, true, genericArgs, numGenericArgs, tc->file, tc->arena);

	for (int i = 0; i < copy->numParams; i++)
	{
		insertSymbol(&copy->scope->symbols, copy->params[i]->name, SYMBOL_VARIABLE, (Node*)copy->params[i], tc->file->handle);
	}

	for (int i = 0; i < copy->numStatements; i++)
	{
		resolveStatement(tc, copy->statements[i]);
	}

	popScope(tc);
	tc->currentScope = lastScope;
	tc->currentFunction = lastFunction;

	return copy;
}

static int getGenericArgIndex(Function* function, StringView name)
{
	SnekAssert(function->isGeneric);
	for (int i = 0; i < function->numGenericArgs; i++)
	{
		if (compareString(function->genericArgs[i]->name, name))
			return i;
	}
	return -1;
}

static bool typeInferMatch(TypeNode* paramType, Type* argType, Function* function, Type** inferredGenericArgs)
{
	if (paramType->type == NODE_NAMED_TYPE)
	{
		NamedType* namedType = (NamedType*)paramType;
		if (namedType->isGeneric)
		{
			if (argType->typeKind == TYPE_STRUCT)
			{
				if (argType->struct_.isGenericInstance)
				{
					if (argType->struct_.numGenericArgs == namedType->numGenericArgs)
					{
						for (int i = 0; i < argType->struct_.numGenericArgs; i++)
						{
							if (!typeInferMatch(namedType->genericArgs[i], argType->struct_.genericArgs[i], function, inferredGenericArgs))
								return false;
						}
						return true;
					}
				}
			}
			return false;
		}
		else
		{
			int genericArgIdx = getGenericArgIndex(function, namedType->name);
			if (genericArgIdx != -1)
			{
				if (inferredGenericArgs[genericArgIdx] && !compareTypes(inferredGenericArgs[genericArgIdx], argType))
				{
					// error
					return false;
				}
				inferredGenericArgs[genericArgIdx] = argType;
				return true;
			}
			return true;
		}
	}
	else if (paramType->type == NODE_POINTER_TYPE)
	{
		PointerType* pointerType = (PointerType*)paramType;
		if (argType->typeKind == TYPE_POINTER)
		{
			return typeInferMatch(pointerType->elementType, argType->pointer.elementType, function, inferredGenericArgs);
		}
		return false;
	}
	else if (paramType->type == NODE_REFERENCE_TYPE)
	{
		ReferenceType* referenceType = (ReferenceType*)paramType;
		if (argType->typeKind == TYPE_REFERENCE)
		{
			return typeInferMatch(referenceType->elementType, argType->reference.elementType, function, inferredGenericArgs);
		}
		return false;
	}
	else if (paramType->type == NODE_OPTIONAL_TYPE)
	{
		OptionalType* optionalType = (OptionalType*)paramType;
		if (argType->typeKind == TYPE_OPTIONAL)
		{
			return typeInferMatch(optionalType->elementType, argType->optional.elementType, function, inferredGenericArgs);
		}
		return false;
	}
	else if (paramType->type == NODE_FUNCTION_TYPE)
	{
		FunctionType* functionType = (FunctionType*)paramType;
		if (argType->typeKind == TYPE_FUNCTION)
		{
			if (functionType->numParams != argType->function.numParams)
				return false;
			for (int i = 0; i < functionType->numParams; i++)
			{
				if (!typeInferMatch(functionType->params[i]->paramType, argType->function.paramTypes[i], function, inferredGenericArgs))
					return false;
			}
			if ((functionType->returnType != nullptr) != (argType->function.returnType != nullptr))
				return false;
			if (functionType->returnType && argType->function.returnType)
			{
				return typeInferMatch(functionType->returnType, argType->function.returnType, function, inferredGenericArgs);
			}
			return true;
		}
		return false;
	}
	else if (paramType->type == NODE_TUPLE_TYPE)
	{
		TupleType* tupleType = (TupleType*)paramType;
		if (argType->typeKind == TYPE_STRUCT)
		{
			if (tupleType->numElementTypes != argType->struct_.numFields)
				return false;
			for (int i = 0; i < tupleType->numElementTypes; i++)
			{
				if (!typeInferMatch(tupleType->elementTypes[i], argType->struct_.fieldTypes[i], function, inferredGenericArgs))
					return false;
			}

			return true;
		}
		return false;
	}
	else if (paramType->type == NODE_ARRAY_TYPE)
	{
		ArrayType* arrayType = (ArrayType*)paramType;
		if (argType->typeKind == TYPE_ARRAY)
		{
			if ((arrayType->size != nullptr) != (argType->array.size != 0))
				return false;
			return typeInferMatch(arrayType->elementType, argType->array.elementType, function, inferredGenericArgs);
		}
		return false;
	}
	else
	{
		SnekAssert(false);
		return false;
	}
}

static bool typeInferGenericFunctionArgs(TypeChecker* tc, Function* function, Expression** args, int numArgs, bool isMemberCall, Type** inferredGenericArgs)
{
	for (int i = 0; i < function->numParams; i++)
	{
		TypeNode* paramType = function->params[i]->paramType;
		Type* argType = args[i]->inferredType;
		if (isMemberCall && i == 0 && isLValue(tc->globalScope, args[0]))
			argType = getPointerType(tc->types, argType, tc->file);
		if (!typeInferMatch(paramType, argType, function, inferredGenericArgs))
			return false;
	}

	for (int i = 0; i < function->numGenericArgs; i++)
	{
		if (!inferredGenericArgs[i])
		{
			// error
			return false;
		}
	}

	return true;
}

uint64_t hashGenericArgs(Type** genericArgs, int numGenericArgs)
{
	uint64_t h = 14695981039346656037ULL; // FNV offset basis

	for (int i = 0; i < numGenericArgs; i++)
		h = (h ^ genericArgs[i]->hash) * 1099511628211ULL;

	return h;
}

static void selectFunctionOverload(TypeChecker* tc, FunctionSet* functionSet, int numArgs, Expression** args, bool isMemberCall, bool isGeneric, Type** genericArgs, int numGenericArgs, int& bestOverload, bool& ambiguous)
{
	int bestScore = 9999;

	for (int i = 0; i < functionSet->count; i++)
	{
		Function* function = functionSet->overloads[i].declaration;
		Type* functionType = function->functionType;

		if (isGeneric && !function->isGeneric)
			continue;
		else if (isGeneric && function->isGeneric)
			functionType = getGenericFunctionType(tc, function, genericArgs, numGenericArgs);
		else if (!isGeneric && function->isGeneric)
		{
			Type* inferredGenericArgs[64] = {};
			if (typeInferGenericFunctionArgs(tc, function, args, numArgs, isMemberCall, inferredGenericArgs))
			{
				functionType = getGenericFunctionType(tc, function, inferredGenericArgs, function->numGenericArgs);
			}
			else
			{
				continue;
			}
		}

		// function has not been resolved yet, eg while evaluating inline function return expressions
		if (!functionType)
			continue;

		bool variadic = functionType->function.variadic;
		Type* variadicType = variadic ? functionType->function.paramTypes[functionType->function.numParams - 1]->array.elementType : nullptr;

		bool argCountMismatch = variadic ?
			numArgs < function->numParams - 1 :
			function->numParams != numArgs;
		if (argCountMismatch)
			continue;

		int currentScore = 0;
		bool valid = true;

		for (int j = 0; j < numArgs; j++)
		{
			Type* argType = args[j]->inferredType;
			Type* paramType = getFunctionParamType(functionType, j);

			int score = argScore(tc, argType, paramType, args[j]);

			if (j == 0 && isMemberCall)
			{
				if (isLValue(tc->globalScope, args[j]) && paramType->typeKind == TYPE_POINTER && compareTypes(argType, paramType->pointer.elementType) ||
					compareTypes(argType, paramType))
					score = 0;
				else
					score = 999;
			}

			if (score > 4)
			{
				valid = false;
				break;
			}

			currentScore += score;
		}
		if (variadic)
			currentScore += 1;
		currentScore *= 2;
		if (functionSet->overloads[i].file != tc->file->handle)
			currentScore += 1;

		if (valid)
		{
			if (currentScore < bestScore)
			{
				bestScore = currentScore;
				bestOverload = i;
				ambiguous = false;
			}
			else if (currentScore == bestScore)
			{
				ambiguous = true;
			}
		}
	}
}

static Type* resolveIdentifier(TypeChecker* tc, Identifier* identifier, bool hasArgs, int numArgs, Expression** args, bool isGeneric, Type** genericArgs, int numGenericArgs)
{
	if (Symbol* symbol = resolveSymbol(tc, identifier->name))
	{
		if (symbol->file == tc->file->handle)
			identifier->resolvedSymbol = symbol;
		identifier->resolvedSymbolHandle = getSymbolHandle(tc, symbol);

		if (symbol->type == SYMBOL_VARIABLE)
		{
			Node* node = symbol->declaration;
			if (node->type == NODE_VARIABLE_DECLARATION)
			{
				VariableDeclaration* variableDeclaration = &node->variableDeclaration;
				return identifier->inferredType = variableDeclaration->variableType->inferredType;
			}
			else if (node->type == NODE_GLOBAL_VARIABLE)
			{
				GlobalVariable* globalVariable = &node->globalVariable;
				return identifier->inferredType = globalVariable->variableType->inferredType;
			}
			else if (node->type == NODE_PARAMETER)
			{
				Parameter* parameter = &node->parameter;

				Type* paramType = parameter->paramType->inferredType;
				SnekAssert(paramType->typeKind < TYPE_COUNT);
				if (parameter->variadic)
					paramType = getArrayType(tc->types, paramType, 0, tc->file);

				return identifier->inferredType = paramType;
			}
			else if (node->type == NODE_FOR)
			{
				For* for_ = &node->for_;
				return identifier->inferredType = &tc->types->primitiveTypes[TYPE_INT32];
			}
			else
			{
				SnekAssert(false);
				return identifier->inferredType = &tc->types->errorType;
			}
		}
		else if (symbol->type == SYMBOL_FUNCTION_SET)
		{
			int bestOverload = -1;

			if (symbol->functionSet.count == 1)
			{
				bestOverload = 0;
			}
			else
			{
				if (hasArgs)
				{
					bool ambiguous = false;
					selectFunctionOverload(tc, &symbol->functionSet, numArgs, args, false, isGeneric, genericArgs, numGenericArgs, bestOverload, ambiguous);

					if (ambiguous)
					{
						char buffer[256];
						buffer[0] = 0;
						strcat(buffer, "(");
						for (int i = 0; i < numArgs; i++)
						{
							strcat(buffer, args[i]->inferredType->name.ptr);
							if (i < numArgs - 1)
								strcat(buffer, ",");
						}
						strcat(buffer, ")");

						error(tc, (Node*)identifier, "Ambiguous overload of function '%.*s' for arguments %s", identifier->name.length, identifier->name.ptr, buffer);
						return identifier->inferredType = &tc->types->errorType;
					}
					else if (bestOverload == -1)
					{
						char buffer[256];
						buffer[0] = 0;
						strcat(buffer, "(");
						for (int i = 0; i < numArgs; i++)
						{
							strcat(buffer, args[i]->inferredType->name.ptr);
							if (i < numArgs - 1)
								strcat(buffer, ",");
						}
						strcat(buffer, ")");

						error(tc, (Node*)identifier, "No overload of function '%.*s' for arguments %s", identifier->name.length, identifier->name.ptr, buffer);
						return identifier->inferredType = &tc->types->errorType;
					}
				}
				else
				{
					error(tc, (Node*)identifier, "Ambiguous identifier, multiple function overloads with name '%.*s'", identifier->name.length, identifier->name.ptr);
					return identifier->inferredType = &tc->types->errorType;
				}
			}

			Function* function = symbol->functionSet.overloads[bestOverload].declaration;

			identifier->functionOverloadID = bestOverload;
			identifier->isGeneric = function->isGeneric;

			if (function->isGeneric && !isGeneric)
			{
				if (hasArgs)
				{
					Type* inferredGenericArgs[64] = {};
					if (typeInferGenericFunctionArgs(tc, function, args, numArgs, false, inferredGenericArgs))
					{
						genericArgs = inferredGenericArgs;
						numGenericArgs = function->numGenericArgs;
					}
					else
					{
						SnekAssert(false);
					}
				}
				else
				{
					return identifier->inferredType = getErrorType(tc->types);
				}
			}

			if (function->isGeneric)
			{
				identifier->genericArgs = tc->arena->copy(genericArgs, numGenericArgs);
				identifier->numGenericArgs = numGenericArgs;

				if (function->genericInstances.capacity == 0)
					initHashTable(&function->genericInstances, tc->arena, 4);
				Function* genericInstance = instantiateGenericFunction(tc, function, genericArgs, numGenericArgs);
				uint64_t genericArgsHash = hashGenericArgs(genericArgs, numGenericArgs);
				addEntry(&function->genericInstances, genericArgsHash, genericInstance);

				return identifier->inferredType = genericInstance->functionType;
			}
			else if (!function->functionType)
			{
				error(tc, (Node*)identifier, "Function '%.*s' referenced in type-defining inline expression must be declared above", identifier->name.length, identifier->name.ptr);
				return identifier->inferredType = &tc->types->errorType;
			}
			else
			{
				return identifier->inferredType = function->functionType;
			}
		}
		else if (symbol->type == SYMBOL_TYPE)
		{
			return identifier->inferredType = &tc->types->primitiveTypes[TYPE_TYPE];
		}
		else
		{
			SnekAssert(false);
			return identifier->inferredType = &tc->types->errorType;
		}
	}
	else
	{
		error(tc, (Node*)identifier, "Undefined variable '%.*s'", identifier->name.length, identifier->name.ptr);
		return identifier->inferredType = &tc->types->errorType;
	}
}

int getFieldIndex(TypeChecker* tc, Type* operandType, StringView name, Expression* operand)
{
	if (operandType->typeKind == TYPE_STRUCT)
	{
		return getFieldIndex(name, operandType->struct_.numFields + operandType->struct_.numOffsetFields, operandType->struct_.fieldNames);
	}
	else if (operandType->typeKind == TYPE_UNION)
	{
		return getFieldIndex(name, operandType->union_.numFields, operandType->union_.fieldNames);
	}
	else if (operandType->typeKind == TYPE_STRING)
	{
		if (compareString(name, "data"))
			return 0;
		else if (compareString(name, "size"))
			return 1;
		return -1;
	}
	else if (operandType->typeKind == TYPE_ARRAY)
	{
		if (compareString(name, "data"))
			return 0;
		else if (compareString(name, "size"))
			return 1;
		return -1;
	}
	else if (operandType->typeKind == TYPE_ANY)
	{
		if (compareString(name, "value"))
			return 0;
		else if (compareString(name, "type"))
			return 1;
		return -1;
	}
	else if (operandType->typeKind == TYPE_TYPE)
	{
		SnekAssert(operand->type == NODE_IDENTIFIER);

		Identifier* typeName = (Identifier*)operand;
		if (Symbol* symbol = getIdentifierSymbol(tc->globalScope, typeName))
		{
			if (symbol->declaration->type == NODE_ENUM)
			{
				Enum* enum_ = &symbol->declaration->enum_;
				return getEnumValue(name, enum_->numValues, enum_->values);
			}
		}
		return -1;
	}

	return -1;
}

static Type* resolveMemberAccess(TypeChecker* tc, MemberAccess* member, bool hasArgs, int numArgs, Expression** args, bool isGeneric, Type** genericArgs, int numGenericArgs)
{
	Type* operandType = resolveExpression(tc, member->operand);

	if (operandType == &tc->types->errorType)
	{
		return member->inferredType = &tc->types->errorType;
	}

	int fieldID = -1;
	{
		Type* structType = operandType;
		if (structType->typeKind == TYPE_POINTER)
			structType = structType->pointer.elementType;

		fieldID = getFieldIndex(tc, structType, member->name, member->operand);
		member->index = fieldID;
	}

	if (fieldID != -1)
	{
		if (operandType->typeKind == TYPE_POINTER)
			operandType = operandType->pointer.elementType;

		if (operandType->typeKind == TYPE_STRUCT)
		{
			return member->inferredType = operandType->struct_.fieldTypes[fieldID];
		}
		else if (operandType->typeKind == TYPE_UNION)
		{
			return member->inferredType = operandType->union_.fieldTypes[fieldID];
		}
		else if (operandType->typeKind == TYPE_STRING)
		{
			if (fieldID == 0)
				return member->inferredType = getPointerType(tc->types, &tc->types->primitiveTypes[TYPE_INT8], tc->file);
			else if (fieldID == 1)
				return member->inferredType = &tc->types->primitiveTypes[TYPE_UINT64];
			else
			{
				SnekAssert(false);
			}
		}
		else if (operandType->typeKind == TYPE_ARRAY)
		{
			if (fieldID == 0)
				return member->inferredType = getPointerType(tc->types, operandType->array.elementType, tc->file);
			else if (fieldID == 1)
				return member->inferredType = &tc->types->primitiveTypes[TYPE_UINT64];
			else
			{
				SnekAssert(false);
			}
		}
		else if (operandType->typeKind == TYPE_ANY)
		{
			if (fieldID == 0)
				return member->inferredType = getPointerType(tc->types, &tc->types->primitiveTypes[TYPE_VOID], tc->file);
			else if (fieldID == 1)
				return member->inferredType = &tc->types->primitiveTypes[TYPE_INT32];
			else
			{
				SnekAssert(false);
			}
		}
		else if (operandType->typeKind == TYPE_TYPE)
		{
			SnekAssert(member->operand->type == NODE_IDENTIFIER);

			Identifier* typeName = (Identifier*)member->operand;
			Symbol* symbol = getIdentifierSymbol(tc->globalScope, typeName);
			SnekAssert(symbol);

			if (symbol->declaration->type == NODE_ENUM)
			{
				Enum* enum_ = &symbol->declaration->enum_;
				return member->inferredType = enum_->enumType;
			}
			else
			{
				SnekAssert(false);
			}
		}
		else
		{
			SnekAssert(false);
		}
	}

	if (Symbol* symbol = resolveSymbol(tc, member->name))
	{
		if (symbol->file == tc->file->handle)
			member->resolvedSymbol = symbol;
		member->resolvedSymbolHandle = getSymbolHandle(tc, symbol);

		if (symbol->type == SYMBOL_FUNCTION_SET)
		{
			int bestOverload = -1;

			if (symbol->functionSet.count == 1)
			{
				bestOverload = 0;
			}
			else
			{
				if (hasArgs)
				{
					int mark = tc->scratch->mark();

					tc->scratch->add(member->operand);

					for (int i = 0; i < numArgs; i++)
					{
						tc->scratch->add(args[i]);
					}

					bool ambiguous = false;
					selectFunctionOverload(tc, &symbol->functionSet, numArgs + 1, tc->scratch->getData<Expression*>(mark), true, isGeneric, genericArgs, numGenericArgs, bestOverload, ambiguous);

					tc->scratch->release(mark);

					if (ambiguous)
					{
						char buffer[256];
						buffer[0] = 0;
						strcat(buffer, "(");
						strcat(buffer, member->operand->inferredType->name.ptr);
						if (numArgs)
							strcat(buffer, ", ");
						for (int i = 0; i < numArgs; i++)
						{
							strcat(buffer, args[i]->inferredType->name.ptr);
							if (i < numArgs - 1)
								strcat(buffer, ",");
						}
						strcat(buffer, ")");

						error(tc, (Node*)member, "Ambiguous overload of function '%.*s.%.*s' for arguments %s", operandType->mangledName.length, operandType->mangledName.ptr, member->name.length, member->name.ptr, buffer);
						return member->inferredType = &tc->types->errorType;
					}
					else if (bestOverload == -1)
					{
						char buffer[256];
						buffer[0] = 0;
						strcat(buffer, "(");
						strcat(buffer, member->operand->inferredType->name.ptr);
						if (numArgs)
							strcat(buffer, ", ");
						for (int i = 0; i < numArgs; i++)
						{
							strcat(buffer, args[i]->inferredType->name.ptr);
							if (i < numArgs - 1)
								strcat(buffer, ",");
						}
						strcat(buffer, ")");

						error(tc, (Node*)member, "No overload of function '%.*s.%.*s' for arguments %s", operandType->name.length, operandType->name.ptr, member->name.length, member->name.ptr, buffer);
						return member->inferredType = &tc->types->errorType;
					}
				}
				else
				{
					error(tc, (Node*)member, "Ambiguous identifier, multiple function overloads with name '%.*s'", member->name.length, member->name.ptr);
					return member->inferredType = &tc->types->errorType;
				}
			}

			Function* function = symbol->functionSet.overloads[bestOverload].declaration;

			member->functionOverloadID = bestOverload;
			member->isGeneric = function->isGeneric;

			Type* inferredGenericArgs[64] = {};
			if (function->isGeneric && !isGeneric)
			{
				if (hasArgs)
				{
					int mark = tc->scratch->mark();

					tc->scratch->add(member->operand);

					for (int i = 0; i < numArgs; i++)
					{
						tc->scratch->add(args[i]);
					}

					if (typeInferGenericFunctionArgs(tc, function, tc->scratch->getData<Expression*>(mark), numArgs + 1, true, inferredGenericArgs))
					{
						genericArgs = inferredGenericArgs;
						numGenericArgs = function->numGenericArgs;
					}
					else
					{
						error(tc, (Node*)member, "Could not type infer all arguments");
						tc->scratch->release(mark);
						return member->inferredType = getErrorType(tc->types);
					}

					tc->scratch->release(mark);
				}
				else
				{
					return member->inferredType = getErrorType(tc->types);
				}
			}

			if (function->isGeneric)
			{
				member->genericArgs = tc->arena->copy(genericArgs, numGenericArgs);
				member->numGenericArgs = numGenericArgs;

				if (function->genericInstances.capacity == 0)
					initHashTable(&function->genericInstances, tc->arena, 4);
				Function* genericInstance = instantiateGenericFunction(tc, function, genericArgs, numGenericArgs);
				uint64_t genericArgsHash = hashGenericArgs(genericArgs, numGenericArgs);
				addEntry(&function->genericInstances, genericArgsHash, genericInstance);

				return member->inferredType = genericInstance->functionType;
			}
			else if (!symbol->functionSet.overloads[bestOverload].declaration->functionType)
			{
				error(tc, (Node*)member, "Function '%.*s' referenced in type-defining inline expression must be declared above", member->name.length, member->name.ptr);
				return member->inferredType = &tc->types->errorType;
			}
			else
			{
				return member->inferredType = symbol->functionSet.overloads[bestOverload].declaration->functionType;
			}
		}
	}

	if (operandType->typeKind == TYPE_STRUCT)
	{
		error(tc, member->name, "Undefined struct field '%.*s.%.*s'", operandType->name.length, operandType->name.ptr, member->name.length, member->name.ptr);
		return member->inferredType = &tc->types->errorType;
	}
	else if (operandType->typeKind == TYPE_UNION)
	{
		error(tc, member->name, "Undefined union field '%.*s.%.*s'", operandType->name.length, operandType->name.ptr, member->name.length, member->name.ptr);
		return member->inferredType = &tc->types->errorType;
	}
	else if (operandType->typeKind == TYPE_STRING)
	{
		error(tc, member->name, "Undefined string field '%.*s.%.*s'", operandType->name.length, operandType->name.ptr, member->name.length, member->name.ptr);
		return member->inferredType = &tc->types->errorType;
	}
	else if (operandType->typeKind == TYPE_ARRAY)
	{
		error(tc, member->name, "Undefined array field '%.*s.%.*s'", operandType->name.length, operandType->name.ptr, member->name.length, member->name.ptr);
		return member->inferredType = &tc->types->errorType;
	}
	else if (operandType->typeKind == TYPE_ANY)
	{
		error(tc, member->name, "Undefined any field '%.*s.%.*s'", operandType->name.length, operandType->name.ptr, member->name.length, member->name.ptr);
		return member->inferredType = &tc->types->errorType;
	}
	else if (operandType->typeKind == TYPE_TYPE)
	{
		SnekAssert(member->operand->type == NODE_IDENTIFIER);

		Identifier* typeName = (Identifier*)member->operand;
		Symbol* symbol = getIdentifierSymbol(tc->globalScope, typeName);
		if (!symbol)
		{
			error(tc, typeName->name, "Unknown symbol '%.*s', workspace might be out of sync", typeName->name.length, typeName->name.ptr);
			return member->inferredType = &tc->types->errorType;
		}

		if (symbol->declaration->type == NODE_ENUM)
		{
			Enum* enum_ = &symbol->declaration->enum_;

			error(tc, member->name, "Undefined enum value '%.*s'", member->name.length, member->name.ptr);
			return member->inferredType = &tc->types->errorType;
		}
		else
		{
			error(tc, (Node*)member->operand, "Undefined namespace '%.*s'", typeName->name.length, typeName->name.ptr);
			return member->inferredType = &tc->types->errorType;
		}
	}
	else
	{
		error(tc, (Node*)member->operand, "Operand of member access must be one of struct, union, string, array, any");
		return member->inferredType = &tc->types->errorType;
	}
}

static Type* resolveGenericOperator(TypeChecker* tc, GenericOperator* genericOperator, bool hasArgs, int numArgs, Expression** args)
{
	int mark = tc->scratch->mark();

	for (int i = 0; i < genericOperator->numGenericArgs; i++)
	{
		Type* genericArg = resolveType(tc, genericOperator->genericArgs[i]);
		tc->scratch->add(genericArg);
	}

	Type** genericArgs = tc->scratch->getData<Type*>(mark);

	Type* result = nullptr;

	if (genericOperator->expression->type == NODE_IDENTIFIER)
	{
		result = resolveIdentifier(tc, (Identifier*)genericOperator->expression, hasArgs, numArgs, args, true, genericArgs, genericOperator->numGenericArgs);
	}
	else if (genericOperator->expression->type == NODE_MEMBER_ACCESS)
	{
		result = resolveMemberAccess(tc, (MemberAccess*)genericOperator->expression, hasArgs, numArgs, args, true, genericArgs, genericOperator->numGenericArgs);
	}
	else
	{
		error(tc, (Node*)genericOperator->expression, "Operand of generic arguments has to be an indentifier or namespaced identifier");
		result = getErrorType(tc->types);
	}

	tc->scratch->release(mark);

	return genericOperator->inferredType = result;
}

static File* getDependencyByModuleName(File* file, StringView name)
{
	for (int i = 0; i < file->dependencies.size; i++)
	{
		FileHandle dependency = file->dependencies[i];
		if (File* file = getFileFromHandle(dependency))
		{
			StringView moduleName = getFileModuleName(file);
			if (compareString(moduleName, name))
			{
				return file;
			}
		}
	}
	return nullptr;
}

static bool fileHasFunction(File* file, Function* function)
{
	for (int i = 0; i < file->ast.numFunctions; i++)
	{
		if (file->ast.functions[i] == function)
			return true;
	}
	return false;
}

static bool tryResolveFunctionCallOperand(TypeChecker* tc, Expression* operand, bool isGeneric, Type** genericArgs, int numGenericArgs)
{
	if (operand->type == NODE_GENERIC_OPERATOR)
	{
		GenericOperator* genericOperator = (GenericOperator*)operand;

		Type* genericArgs[64];
		int numGenericArgs = genericOperator->numGenericArgs;

		for (int i = 0; i < genericOperator->numGenericArgs; i++)
		{
			Type* genericArg = resolveType(tc, genericOperator->genericArgs[i]);
			genericArgs[i] = genericArg;
		}

		if (tryResolveFunctionCallOperand(tc, genericOperator->expression, true, genericArgs, numGenericArgs))
		{
			genericOperator->inferredType = genericOperator->expression->inferredType;

			return true;
		}
	}
	else if (operand->type == NODE_IDENTIFIER)
	{
		Identifier* identifier = (Identifier*)operand;

		if (Symbol* symbol = resolveSymbol(tc, identifier->name))
		{
			if (symbol->type == SYMBOL_FUNCTION_SET)
			{
				if (symbol->functionSet.count == 1)
				{
					Type* type = resolveIdentifier(tc, identifier, false, 0, nullptr, isGeneric, genericArgs, numGenericArgs);
					if (type != getErrorType(tc->types))
						return true;
				}
				else
				{
					// maybe try exclude some overloads by looking at expression nodes?
				}
			}
		}
	}
	else if (operand->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* member = (MemberAccess*)operand;

		if (member->operand->type == NODE_IDENTIFIER && !resolveSymbol(tc, ((Identifier*)member->operand)->name))
		{
			File* functionNameSpace = nullptr;
			if (member->operand->type == NODE_IDENTIFIER)
			{
				Identifier* nameSpace = (Identifier*)member->operand;
				functionNameSpace = getDependencyByModuleName(tc->file, nameSpace->name);
			}

			if (functionNameSpace)
			{
				if (Symbol* symbol = resolveSymbol(tc, member->name))
				{
					if (symbol->type == SYMBOL_FUNCTION_SET)
					{
						for (int i = 0; i < symbol->functionSet.count; i++)
						{
							Function* overload = symbol->functionSet.overloads[i].declaration;

							if (fileHasFunction(functionNameSpace, overload))
							{
								member->resolvedSymbol = symbol;
								member->functionOverloadID = i;
								member->functionNameSpace = functionNameSpace->handle;
								member->inferredType = overload->functionType;
								member->isGeneric = overload->isGeneric;
								return true;

								/*
								if (symbol->file == tc->file->handle)
									member->resolvedSymbol = symbol;
								member->resolvedSymbolHandle = getSymbolHandle(tc, symbol);
								member->functionOverloadID = i;
								member->functionNameSpace = functionNameSpace->handle;
								return member->inferredType = overload->functionType;
								*/
							}
						}
					}
				}
			}
		}

		if (Symbol* symbol = resolveSymbol(tc, member->name))
		{
			if (symbol->type == SYMBOL_FUNCTION_SET)
			{
				if (symbol->functionSet.count == 1)
				{
					Type* type = resolveMemberAccess(tc, member, false, 0, nullptr, isGeneric, genericArgs, numGenericArgs);
					if (type != getErrorType(tc->types))
						return true;
				}
				else
				{
					// maybe try exclude some overloads by looking at expression nodes?
				}
			}
		}
	}
	return false;
}

static Type* resolveExpression(TypeChecker* tc, Expression* expression, Type* expectedType)
{
	if (expression->type == NODE_ERROR_EXPRESSION)
	{
		return expression->inferredType = &tc->types->errorType;
	}
	if (expression->type == NODE_INT_LITERAL)
	{
		IntLiteral* intLiteral = (IntLiteral*)expression;

		Type* intType = nullptr;
		if (expectedType)
		{
			expectedType = unwrapType(expectedType);
			if (isIntegerType(expectedType))
				intType = expectedType;
		}

		intLiteral->intValue = stringToIntConstant(tc, (Node*)intLiteral, intLiteral->value, &intLiteral->negative, &intLiteral->base, &intType);

		return expression->inferredType = intType;
	}
	else if (expression->type == NODE_FLOAT_LITERAL)
	{
		FloatLiteral* floatLiteral = (FloatLiteral*)expression;

		Type* floatType = expectedType && isFloatingPointType(expectedType) ? expectedType : nullptr;
		floatLiteral->floatValue = stringToFloatConstant(tc, (Node*)floatLiteral, floatLiteral->value, &floatType);

		return expression->inferredType = floatType;
	}
	else if (expression->type == NODE_STRING_LITERAL)
	{
		if (expectedType && expectedType->typeKind == TYPE_STRING)
			return expression->inferredType = expectedType;
		else if (expectedType && expectedType->typeKind == TYPE_POINTER && expectedType->pointer.elementType->typeKind == TYPE_INT8)
			return expression->inferredType = expectedType;
		else
		{
			return expression->inferredType = &tc->types->primitiveTypes[TYPE_STRING];
		}
	}
	else if (expression->type == NODE_CHAR_LITERAL)
	{
		return expression->inferredType = &tc->types->primitiveTypes[TYPE_INT8];
	}
	else if (expression->type == NODE_TRUE)
	{
		return expression->inferredType = &tc->types->primitiveTypes[TYPE_BOOL];
	}
	else if (expression->type == NODE_FALSE)
	{
		return expression->inferredType = &tc->types->primitiveTypes[TYPE_BOOL];
	}
	else if (expression->type == NODE_NULL_LITERAL)
	{
		if (expectedType && expectedType->typeKind == TYPE_POINTER)
			return expression->inferredType = expectedType;
		else if (expectedType && expectedType->typeKind == TYPE_STRING)
			return expression->inferredType = expectedType;
		else
			return expression->inferredType = getPointerType(tc->types, &tc->types->primitiveTypes[TYPE_VOID], tc->file);
	}
	else if (expression->type == NODE_SIZEOF)
	{
		Sizeof* sizeof_ = (Sizeof*)expression;

		if (sizeof_->expression)
		{
			sizeof_->expressionType = resolveExpression(tc, sizeof_->expression);
			if (sizeof_->expressionType->typeKind == TYPE_TYPE)
			{
				Symbol* symbol = sizeof_->expression->type == NODE_IDENTIFIER ? getIdentifierSymbol(tc->globalScope, (Identifier*)sizeof_->expression) : nullptr;
				if (symbol)
				{
					SnekAssert(symbol->type == SYMBOL_TYPE);
					Node* declaration = symbol->declaration;
					if (declaration->type == NODE_STRUCT)
						sizeof_->expressionType = declaration->struct_.structType;
					else if (declaration->type == NODE_UNION)
						sizeof_->expressionType = declaration->union_.unionType;
					else if (declaration->type == NODE_ENUM)
						sizeof_->expressionType = declaration->enum_.enumType;
					else if (declaration->type == NODE_TYPEDEF)
						sizeof_->expressionType = declaration->typedef_.aliasType;
					else
					{
						SnekAssert(false);
					}
				}
			}
		}
		else if (sizeof_->targetType)
		{
			sizeof_->expressionType = resolveType(tc, sizeof_->targetType);
		}
		else
		{
			SnekAssert(false);
		}

		return expression->inferredType = getUInt64Type(tc->types);
	}
	else if (expression->type == NODE_IDENTIFIER)
	{
		Identifier* identifier = (Identifier*)expression;
		return resolveIdentifier(tc, identifier, false, 0, nullptr, false, nullptr, 0);
	}
	else if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		CompoundExpression* compound = (CompoundExpression*)expression;
		resolveExpression(tc, compound->value, expectedType);
		return expression->inferredType = compound->value->inferredType;
	}
	else if (expression->type == NODE_EXPRESSION_LIST)
	{
		ExpressionList* expressionList = (ExpressionList*)expression;

		if (expectedType && expectedType->typeKind == TYPE_STRUCT)
		{
			expression->inferredType = expectedType;

			if (expectedType->struct_.numFields != expressionList->numValues)
			{
				error(tc, (Node*)expressionList, "%d initializer values should be %d for type '%.*s'", expressionList->numValues, expectedType->struct_.numFields, expectedType->name.length, expectedType->name.ptr);
				return expression->inferredType;
			}

			for (int i = 0; i < expressionList->numValues; i++)
			{
				if (expressionList->values[i])
				{
					Type* targetType = expectedType->struct_.fieldTypes[i];

					resolveExpression(tc, expressionList->values[i], targetType);

					Type* fieldType = expressionList->values[i]->inferredType;

					if (fieldType != getErrorType(tc->types) && targetType != getErrorType(tc->types) && !isAssignable(tc, fieldType, isLValue(tc->globalScope, expressionList->values[i]), targetType, &expressionList->values[i]))
					{
						if (expectedType->struct_.fieldNames)
						{
							StringView fieldName = expectedType->struct_.fieldNames[i];
							error(tc, (Node*)expressionList->values[i], "Can't assign value of type '%.*s' to struct field '%.*s' of type '%.*s'", fieldType->name.length, fieldType->name.ptr, fieldName.length, fieldName.ptr, targetType->name.length, targetType->name.ptr);
						}
						else
						{
							error(tc, (Node*)expressionList->values[i], "Can't assign value of type '%.*s' to struct field #%d of type '%.*s'", fieldType->name.length, fieldType->name.ptr, i, targetType->name.length, targetType->name.ptr);
						}
					}
				}
			}

			return expression->inferredType;
		}
		else
		{
			int mark = tc->scratch->mark();

			for (int i = 0; i < expressionList->numValues; i++)
			{
				if (expressionList->values[i])
				{
					resolveExpression(tc, expressionList->values[i]);
					tc->scratch->add(expressionList->values[i]->inferredType);
				}
				else
				{
					tc->scratch->add(getErrorType(tc->types));
				}
			}

			Type** valueTypes = tc->scratch->getData<Type*>(mark);

			expression->inferredType = getAnonymousStructType(tc->types, expressionList->numValues, valueTypes, nullptr, tc->file);

			tc->scratch->release(mark);

			return expression->inferredType;
		}
	}
	else if (expression->type == NODE_ARRAY_INITIALIZER)
	{
		ArrayInitializer* arrayInitializer = (ArrayInitializer*)expression;

		Type* elementType = expectedType && expectedType->typeKind == TYPE_ARRAY ? expectedType->array.elementType : nullptr;

		for (int i = 0; i < arrayInitializer->numValues; i++)
		{
			if (arrayInitializer->values[i])
			{
				resolveExpression(tc, arrayInitializer->values[i], elementType);

				Type* valueType = arrayInitializer->values[i]->inferredType;
				if (!elementType)
					elementType = valueType;

				if (!isErrorType(elementType) && !isAssignable(tc, valueType, isLValue(tc->globalScope, arrayInitializer->values[i]), elementType, &arrayInitializer->values[i]))
				{
					error(tc, (Node*)arrayInitializer->values[i], "Can't assign value of type '%.*s' to array element #%d of type '%.*s'", valueType->name.length, valueType->name.ptr, i, elementType->name.length, elementType->name.ptr);
				}
			}
		}

		return expression->inferredType = expectedType && expectedType->typeKind == TYPE_ARRAY ? expectedType : getArrayType(tc->types, elementType, arrayInitializer->numValues, tc->file);
	}
	else if (expression->type == NODE_BINARY_OPERATOR)
	{
		BinaryOperator* binaryOperator = (BinaryOperator*)expression;

		Type* left = nullptr, * right = nullptr;

		if (binaryOperator->left->type == NODE_IMPLICIT_ENUM_MEMBER)
		{
			right = resolveExpression(tc, binaryOperator->right);
			left = resolveExpression(tc, binaryOperator->left, right);
		}
		else if (binaryOperator->right->type == NODE_IMPLICIT_ENUM_MEMBER)
		{
			left = resolveExpression(tc, binaryOperator->left);
			right = resolveExpression(tc, binaryOperator->right, left);
		}
		else
		{
			left = resolveExpression(tc, binaryOperator->left);
			right = resolveExpression(tc, binaryOperator->right);
		}

		if (left == &tc->types->errorType || right == &tc->types->errorType)
		{
			return binaryOperator->inferredType = expression->inferredType = &tc->types->errorType;
		}

		if (left->typeKind == TYPE_ENUM && compareTypes(left->enum_.valueType, right))
		{
			left = left->enum_.valueType;
			insertImplicitCast(tc, &binaryOperator->left, right);
		}
		else if (right->typeKind == TYPE_ENUM && compareTypes(right->enum_.valueType, left))
		{
			right = right->enum_.valueType;
			insertImplicitCast(tc, &binaryOperator->right, left);
		}
		else if (left->typeKind == TYPE_ALIAS && compareTypes(left->alias.valueType, right))
		{
			left = left->alias.valueType;
			insertImplicitCast(tc, &binaryOperator->left, right);
		}
		else if (right->typeKind == TYPE_ALIAS && compareTypes(right->alias.valueType, left))
		{
			right = right->alias.valueType;
			insertImplicitCast(tc, &binaryOperator->right, left);
		}

		if (isErrorType(left) || isErrorType(right))
		{
			return binaryOperator->inferredType = getErrorType(tc->types);
		}

		// todo check operator overload

		if (binaryOperator->op == OPERATOR_ADD || binaryOperator->op == OPERATOR_SUBTRACT || binaryOperator->op == OPERATOR_MULTIPLY || binaryOperator->op == OPERATOR_DIVIDE || binaryOperator->op == OPERATOR_MODULO)
			return binaryOperator->inferredType = typeCheckArithmeticOperator(tc, binaryOperator->op, left, right, binaryOperator, expectedType, &binaryOperator->left, &binaryOperator->right);
		else if (binaryOperator->op == OPERATOR_EQUALS || binaryOperator->op == OPERATOR_NOT_EQUALS || binaryOperator->op == OPERATOR_LESS || binaryOperator->op == OPERATOR_LESS_EQUALS || binaryOperator->op == OPERATOR_GREATER || binaryOperator->op == OPERATOR_GREATER_EQUALS)
			return binaryOperator->inferredType = typeCheckComparisonOperator(tc, binaryOperator, left, right);
		else if (binaryOperator->op == OPERATOR_BITWISE_AND || binaryOperator->op == OPERATOR_BITWISE_XOR || binaryOperator->op == OPERATOR_BITWISE_OR || binaryOperator->op == OPERATOR_BITSHIFT_LEFT || binaryOperator->op == OPERATOR_BITSHIFT_RIGHT)
			return binaryOperator->inferredType = typeCheckBitwiseOperator(tc, binaryOperator, left, right);
		else if (binaryOperator->op == OPERATOR_LOGICAL_AND || binaryOperator->op == OPERATOR_LOGICAL_OR)
			return binaryOperator->inferredType = typeCheckLogicalOperator(tc, binaryOperator, left, right);
		else
		{
			SnekAssert(false);
			return binaryOperator->inferredType = &tc->types->errorType;
		}
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = (UnaryOperator*)expression;

		Type* operandType = resolveExpression(tc, unaryOperator->operand);

		if (operandType == &tc->types->errorType)
			return unaryOperator->inferredType = operandType;

		if (unaryOperator->op == OPERATOR_LOGICAL_NOT)
		{
			if (!isTruthyType(operandType))
			{
				error(tc, (Node*)unaryOperator->operand, "Operand of logical not operator must be a bool or number");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			if (operandType->typeKind != TYPE_BOOL)
				insertImplicitCast(tc, &unaryOperator->operand, &tc->types->primitiveTypes[TYPE_BOOL]);

			return unaryOperator->inferredType = &tc->types->primitiveTypes[TYPE_BOOL];
		}
		else if (unaryOperator->op == OPERATOR_BITWISE_NOT)
		{
			if (!isIntegerType(operandType))
			{
				error(tc, (Node*)unaryOperator->operand, "Operand of bitwise not operator must be an integer");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			return unaryOperator->inferredType = operandType;
		}
		else if (unaryOperator->op == OPERATOR_MINUS_PREFIX)
		{
			if (!isNumericType(operandType))
			{
				error(tc, (Node*)unaryOperator->operand, "Operand of negate operator must be a number");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			return unaryOperator->inferredType = operandType;
		}
		else if (unaryOperator->op == OPERATOR_PLUS_PREFIX)
		{
			if (!isIntegerType(operandType))
			{
				error(tc, (Node*)unaryOperator->operand, "Operand of plus operator must be an integer");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			return unaryOperator->inferredType = operandType;
		}
		else if (unaryOperator->op == OPERATOR_DEREFERENCE)
		{
			if (operandType->typeKind != TYPE_POINTER)
			{
				error(tc, (Node*)unaryOperator->operand, "Cannot deference non-pointer type");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			Type* targetType = operandType->pointer.elementType;

			if (targetType->typeKind == TYPE_VOID)
			{
				error(tc, (Node*)unaryOperator, "Cannot deference void pointer");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			return unaryOperator->inferredType = targetType;
		}
		else if (unaryOperator->op == OPERATOR_ADDRESS)
		{
			if (!isLValue(tc->globalScope, unaryOperator->operand))
			{
				error(tc, (Node*)unaryOperator->operand, "Cannot take address of rvalue expression");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			return unaryOperator->inferredType = getPointerType(tc->types, operandType, tc->file);
		}
		else if (unaryOperator->op == OPERATOR_INCREMENT_PREFIX || unaryOperator->op == OPERATOR_DECREMENT_PREFIX
			|| unaryOperator->op == OPERATOR_INCREMENT_POSTFIX || unaryOperator->op == OPERATOR_DECREMENT_POSTFIX)
		{
			if (!isLValue(tc->globalScope, unaryOperator->operand))
			{
				error(tc, (Node*)unaryOperator->operand, "Cannot increment/decrement rvalue expression");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			if (!isIntegerType(operandType) && !isFloatingPointType(operandType) && operandType->typeKind != TYPE_POINTER)
			{
				error(tc, (Node*)unaryOperator->operand, "Increment/decrement operator requires scalar or pointer type");
				return unaryOperator->inferredType = &tc->types->errorType;
			}

			return unaryOperator->inferredType = operandType;
		}
		else
		{
			SnekAssert(false);
			return unaryOperator->inferredType = &tc->types->errorType;
		}
	}
	else if (expression->type == NODE_FUNCTION_CALL)
	{
		FunctionCall* functionCall = (FunctionCall*)expression;

		Function* function = nullptr;

		if (tryResolveFunctionCallOperand(tc, functionCall->expression, false, nullptr, 0))
		{
			Expression* operand = functionCall->expression;

			if (operand->type == NODE_GENERIC_OPERATOR)
			{
				GenericOperator* genericOperator = (GenericOperator*)operand;
				operand = genericOperator->expression;
			}

			if (operand->type == NODE_IDENTIFIER)
			{
				Identifier* identifier = (Identifier*)operand;
				if (Symbol* symbol = getIdentifierSymbol(tc->globalScope, identifier))
				{
					if (symbol->type == SYMBOL_FUNCTION_SET)
						function = symbol->functionSet.overloads[identifier->functionOverloadID].declaration;
				}
			}
			else if (operand->type == NODE_MEMBER_ACCESS)
			{
				MemberAccess* member = (MemberAccess*)operand;
				if (Symbol* symbol = getMemberAccessSymbol(tc->globalScope, member))
				{
					if (symbol->type == SYMBOL_FUNCTION_SET)
						function = symbol->functionSet.overloads[member->functionOverloadID].declaration;
				}
			}
		}
		else
		{
			for (int i = 0; i < functionCall->numArgs; i++)
			{
				resolveExpression(tc, functionCall->args[i]);
			}

			if (functionCall->expression->type == NODE_GENERIC_OPERATOR)
			{
				GenericOperator* genericOperator = (GenericOperator*)functionCall->expression;

				Type* genericArgs[64];
				for (int i = 0; i < genericOperator->numGenericArgs; i++)
				{
					Type* genericArg = resolveType(tc, genericOperator->genericArgs[i]);
					genericArgs[i] = genericArg;
				}

				resolveGenericOperator(tc, genericOperator, true, functionCall->numArgs, functionCall->args);

				if (genericOperator->expression->type == NODE_IDENTIFIER)
				{
					Identifier* identifier = (Identifier*)genericOperator->expression;
					if (Symbol* symbol = getIdentifierSymbol(tc->globalScope, identifier))
					{
						if (symbol->type == SYMBOL_FUNCTION_SET)
							function = symbol->functionSet.overloads[identifier->functionOverloadID].declaration;
					}
				}
				else if (genericOperator->expression->type == NODE_MEMBER_ACCESS)
				{
					MemberAccess* member = (MemberAccess*)genericOperator->expression;
					if (Symbol* symbol = getMemberAccessSymbol(tc->globalScope, member))
					{
						if (symbol->type == SYMBOL_FUNCTION_SET)
							function = symbol->functionSet.overloads[member->functionOverloadID].declaration;
					}
				}
			}
			else if (functionCall->expression->type == NODE_IDENTIFIER)
			{
				Identifier* identifier = (Identifier*)functionCall->expression;
				resolveIdentifier(tc, identifier, true, functionCall->numArgs, functionCall->args, false, nullptr, 0);
				if (Symbol* symbol = getIdentifierSymbol(tc->globalScope, identifier))
				{
					if (symbol->type == SYMBOL_FUNCTION_SET)
						function = symbol->functionSet.overloads[identifier->functionOverloadID].declaration;
				}
			}
			else if (functionCall->expression->type == NODE_MEMBER_ACCESS)
			{
				MemberAccess* member = (MemberAccess*)functionCall->expression;

				resolveMemberAccess(tc, member, true, functionCall->numArgs, functionCall->args, false, nullptr, 0);
				if (Symbol* symbol = getMemberAccessSymbol(tc->globalScope, member))
				{
					if (symbol->type == SYMBOL_FUNCTION_SET)
						function = symbol->functionSet.overloads[member->functionOverloadID].declaration;
				}
			}
			else
			{
				resolveExpression(tc, functionCall->expression);
			}
		}

		Type* functionType = functionCall->expression->inferredType;

		functionType = unwrapType(functionType);

		if (functionType == &tc->types->errorType)
		{
			return expression->inferredType = &tc->types->errorType;
		}

		int numArgs = functionCall->numArgs;
		bool memberFunction = false;
		Expression** memberFunctionOperand = nullptr;

		if (functionCall->expression->type == NODE_MEMBER_ACCESS)
		{
			MemberAccess* member = (MemberAccess*)functionCall->expression;
			if (!member->functionNameSpace)
			{
				memberFunction = true;
				memberFunctionOperand = &member->operand;
				numArgs++;
			}
		}
		else if (functionCall->expression->type == NODE_GENERIC_OPERATOR)
		{
			GenericOperator* genericOperator = (GenericOperator*)functionCall->expression;
			if (genericOperator->expression->type == NODE_MEMBER_ACCESS)
			{
				MemberAccess* member = (MemberAccess*)genericOperator->expression;
				if (!member->functionNameSpace)
				{
					memberFunction = true;
					memberFunctionOperand = &member->operand;
					numArgs++;
				}
			}
		}

		if (functionType->typeKind != TYPE_FUNCTION)
		{
			error(tc, (Node*)functionCall->expression, "Operand of function call must be of type function");
			return expression->inferredType = &tc->types->errorType;
		}
		else
		{
			if (functionType->function.variadic ? numArgs < functionType->function.numParams - 1 : numArgs != functionType->function.numParams)
			{
				if (memberFunction)
					error(tc, (Node*)functionCall, "Incorrect number of member function arguments: %d, should be %d", functionCall->numArgs, functionType->function.numParams - 1);
				else
					error(tc, (Node*)functionCall, "Incorrect number of function arguments: %d, should be %d", numArgs, functionType->function.numParams);

				return expression->inferredType = getErrorType(tc->types);
			}

			for (int i = 0; i < functionCall->numArgs; i++)
			{
				resetExpression(&functionCall->args[i]);
				Type* paramType = getFunctionParamType(functionType, i);
				resolveExpression(tc, functionCall->args[i], paramType);
			}

			for (int i = 0; i < numArgs; i++)
			{
				Expression** argRef = memberFunction ? (i == 0 ? memberFunctionOperand : &functionCall->args[i - 1]) : &functionCall->args[i];
				Expression* arg = *argRef;
				Type* argType = arg->inferredType;
				if (argType == &tc->types->errorType)
					continue;

				Type* paramType = nullptr;
				if (i < functionType->function.numParams)
					paramType = functionType->function.paramTypes[i];

				if (functionType->function.variadic && i >= functionType->function.numParams - 1)
				{
					SnekAssert(functionType->function.paramTypes[functionType->function.numParams - 1]->typeKind == TYPE_ARRAY);
					paramType = functionType->function.paramTypes[functionType->function.numParams - 1]->array.elementType;
				}

				if (paramType && memberFunction && i == 0)
				{
					if (compareTypes(argType, paramType) || paramType->typeKind == TYPE_POINTER && compareTypes(paramType->pointer.elementType, argType) && isLValue(tc->globalScope, arg))
					{
						//
					}
					else
					{
						SnekAssert(false);
					}
				}
				else if (paramType)
				{
					if (paramType->typeKind == TYPE_REFERENCE && argType->typeKind != TYPE_REFERENCE)
					{
						if (compareTypes(paramType->reference.elementType, argType))
						{
							insertImplicitCast(tc, argRef, paramType);
						}
						else
						{
							error(tc, (Node*)arg, "Cannot pass value of type '%.*s' to function parameter of type '%.*s'", argType->name.length, argType->name.ptr, paramType->name.length, paramType->name.ptr);
						}
					}
					else if (functionType->function.variadic && i == functionType->function.numParams - 1
						&& numArgs == functionType->function.numParams
						&& compareTypes(functionType->function.paramTypes[i], argType))
					{
					}
					else
					{
						if (!isAssignable(tc, argType, isLValue(tc->globalScope, arg), paramType, argRef))
						{
							if (function)
							{
								StringView paramName = function->params[i]->name;
								error(tc, (Node*)arg, "Cannot pass value of type '%.*s' to function parameter '%.*s' of type '%.*s'", argType->name.length, argType->name.ptr, paramName.length, paramName.ptr, paramType->name.length, paramType->name.ptr);
							}
							else
							{
								error(tc, (Node*)arg, "Cannot pass value of type '%.*s' to function parameter of type '%.*s'", argType->name.length, argType->name.ptr, paramType->name.length, paramType->name.ptr);
							}
						}
					}
				}
			}

			return expression->inferredType = (functionType->function.returnType ? functionType->function.returnType : getVoidType(tc->types));
		}
	}
	else if (expression->type == NODE_ARRAY_SUBSCRIPT)
	{
		ArraySubscript* subscript = (ArraySubscript*)expression;

		Type* operandType = resolveExpression(tc, subscript->operand);

		resolveExpression(tc, subscript->arg, getUInt64Type(tc->types));

		if (operandType->typeKind == TYPE_STRING)
		{
			return expression->inferredType = &tc->types->primitiveTypes[TYPE_INT8];
		}
		else if (operandType->typeKind == TYPE_ARRAY)
		{
			return expression->inferredType = operandType->array.elementType;
		}
		else if (operandType->typeKind == TYPE_POINTER)
		{
			return expression->inferredType = operandType->pointer.elementType;
		}
		else
		{
			error(tc, (Node*)subscript->operand, "Operand of subscript operator must be one of array, string, pointer");
			return expression->inferredType = &tc->types->errorType;
		}
	}
	else if (expression->type == NODE_ARRAY_SLICE)
	{
		ArraySlice* slice = (ArraySlice*)expression;

		Type* operandType = resolveExpression(tc, slice->operand);

		if (slice->low)
			resolveExpression(tc, slice->low, getUInt64Type(tc->types));
		if (slice->high)
			resolveExpression(tc, slice->high, getUInt64Type(tc->types));

		if (operandType->typeKind == TYPE_STRING)
		{
			return expression->inferredType = operandType;
		}
		else if (operandType->typeKind == TYPE_ARRAY)
		{
			if (operandType->array.size == 0)
				return expression->inferredType = operandType;
			else
				return expression->inferredType = getArrayType(tc->types, operandType->array.elementType, 0, tc->file);
		}
		else if (operandType->typeKind == TYPE_POINTER)
		{
			if (!slice->high)
			{
				error(tc, (Node*)expression, "Slice operator on pointer needs an upper bound");
			}

			return expression->inferredType = getArrayType(tc->types, operandType->pointer.elementType, 0, tc->file);
		}
		else
		{
			error(tc, (Node*)slice->operand, "Operand of slice operator must be one of array, string, pointer");
			return expression->inferredType = &tc->types->errorType;
		}
	}
	else if (expression->type == NODE_GENERIC_OPERATOR)
	{
		GenericOperator* genericOperator = (GenericOperator*)expression;

		return genericOperator->inferredType = resolveGenericOperator(tc, genericOperator, false, 0, nullptr);
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* member = (MemberAccess*)expression;
		return resolveMemberAccess(tc, member, false, 0, nullptr, false, nullptr, 0);
	}
	else if (expression->type == NODE_IMPLICIT_ENUM_MEMBER)
	{
		ImplicitEnumMember* member = (ImplicitEnumMember*)expression;

		if (!expectedType || expectedType->typeKind != TYPE_ENUM)
		{
			error(tc, (Node*)member, "Unable to infer type of implicit enum member");
			return expression->inferredType = getErrorType(tc->types);
		}

		Enum* declaration = expectedType->enum_.declaration;
		member->index = getEnumValue(member->name, declaration->numValues, declaration->values);

		if (member->index == -1)
		{
			error(tc, (Node*)member, "Undefined enum member '%.*s.%.*s'", declaration->name.length, declaration->name.ptr, member->name.length, member->name.ptr);
		}

		return expression->inferredType = expectedType;
	}
	else if (expression->type == NODE_TERNARY_CONDITION)
	{
		TernaryCondition* ternary = (TernaryCondition*)expression;

		Type* conditionType = resolveExpression(tc, ternary->condition);
		Type* thenType = resolveExpression(tc, ternary->then);
		Type* elseType = resolveExpression(tc, ternary->else_);

		if (isErrorType(conditionType) || isErrorType(thenType) || isErrorType(elseType))
		{
			return expression->inferredType = getErrorType(tc->types);
		}

		if (!isTruthyType(conditionType))
		{
			error(tc, (Node*)ternary->condition, "Ternary condition must be bool or scalar");
		}
		else if (conditionType->typeKind != TYPE_BOOL)
		{
			insertImplicitCast(tc, &ternary->condition, &tc->types->primitiveTypes[TYPE_BOOL]);
		}

		if (thenType == &tc->types->errorType || elseType == &tc->types->errorType)
		{
			return expression->inferredType = &tc->types->errorType;
		}

		Type* commonType = nullptr;
		if (thenType == elseType)
			commonType = thenType;
		else if (thenType->typeKind == TYPE_POINTER && elseType->typeKind == TYPE_POINTER)
			commonType = thenType;
		else
		{
			commonType = getCommonNumericType(thenType, elseType);
		}

		if (!commonType)
		{
			error(tc, (Node*)expression, "Incompatible types in ternary branches: ? '%.*s' : '%.*s'", thenType->name.length, thenType->name.ptr, elseType->name.length, elseType->name.ptr);
			return expression->inferredType = &tc->types->errorType;
		}

		if (thenType != commonType)
			insertImplicitCast(tc, &ternary->then, commonType);
		if (elseType != commonType)
			insertImplicitCast(tc, &ternary->else_, commonType);

		return expression->inferredType = commonType;
	}
	else if (expression->type == NODE_CAST)
	{
		Cast* cast = (Cast*)expression;

		// targetType can only be null for implicit casts inserted by the compiler.
		// those casts are already resolved and can only appear on re-typecheck
		SnekAssert(!cast->implicit);

		Type* targetType = resolveType(tc, cast->targetType);
		Type* expressionType = resolveExpression(tc, cast->expression);
		Type* expressionType2 = cast->expression2 ? resolveExpression(tc, cast->expression2) : nullptr;

		if (isErrorType(targetType) || isErrorType(expressionType) || expressionType2 && isErrorType(expressionType2))
		{
			return expression->inferredType = &tc->types->errorType;
		}

		if (targetType->typeKind == TYPE_STRING)
		{
			if (expressionType2)
			{
				if (isCharPointerType(expressionType) && isIntegerType(expressionType2))
				{
					return expression->inferredType = targetType;
				}
				else
				{
					error(tc, (Node*)expression, "String initializer arguments must be 'int8*' and 'int'");
					return expression->inferredType = getErrorType(tc->types);
				}
			}
			else
			{
				if (isCharPointerType(expressionType))
				{
					return expression->inferredType = targetType;
				}
			}
		}
		else
		{
			if (expressionType2)
			{
				error(tc, (Node*)expression, "Too many arguments for cast to '%.*s'", targetType->name.length, targetType->name.ptr);
				return expression->inferredType = getErrorType(tc->types);
			}
		}

		if (!isCastLegal(expressionType, targetType))
		{
			error(tc, (Node*)expression, "Illegal cast from '%.*s' to '%.*s'", expressionType->name.length, expressionType->name.ptr, targetType->name.length, targetType->name.ptr);
			return expression->inferredType = &tc->types->errorType;
		}

		return expression->inferredType = targetType;
	}

	SnekAssert(false);
	return expression->inferredType = &tc->types->errorType;
}

static void resolveStatement(TypeChecker* tc, Statement* statement)
{
	SnekAssert(tc->currentFunction);

	if (statement->type == NODE_ERROR_STATEMENT)
	{
	}
	else if (statement->type == NODE_BLOCK_STATEMENT)
	{
		BlockStatement* block = (BlockStatement*)statement;

		block->scope = pushScope(tc);

		for (int i = 0; i < block->numStatements; i++)
		{
			if (block->statements[i])
				resolveStatement(tc, block->statements[i]);
		}

		popScope(tc);
	}
	else if (statement->type == NODE_IF)
	{
		If* if_ = (If*)statement;

		Type* conditionType = resolveExpression(tc, if_->condition);

		resolveStatement(tc, if_->then);

		if (if_->else_)
		{
			resolveStatement(tc, if_->else_);
		}

		if (conditionType != &tc->types->errorType)
		{
			if (!isTruthyType(conditionType))
			{
				error(tc, (Node*)if_->condition, "if condition must be bool or scalar");
			}
			else if (conditionType->typeKind != TYPE_BOOL)
			{
				insertImplicitCast(tc, &if_->condition, &tc->types->primitiveTypes[TYPE_BOOL]);
			}
		}
	}
	else if (statement->type == NODE_WHILE)
	{
		While* while_ = (While*)statement;

		Type* conditionType = resolveExpression(tc, while_->condition);

		tc->loopDepth++;
		resolveStatement(tc, while_->then);
		tc->loopDepth--;

		if (!isTruthyType(conditionType))
		{
			error(tc, (Node*)while_->condition, "while condition must be bool or scalar");
		}
		else if (conditionType->typeKind != TYPE_BOOL)
		{
			insertImplicitCast(tc, &while_->condition, &tc->types->primitiveTypes[TYPE_BOOL]);
		}
	}
	else if (statement->type == NODE_FOR)
	{
		For* for_ = (For*)statement;

		tc->loopDepth++;
		for_->scope = pushScope(tc);

		Type* startValueType = for_->startValue ? resolveExpression(tc, for_->startValue) : getInt32Type(tc->types);
		Type* compareValueType = resolveExpression(tc, for_->compareValue);

		if (startValueType != getErrorType(tc->types) && !isNumericType(startValueType))
		{
			error(tc, (Node*)for_->startValue, "Initial value of for iterator must be a scalar");
		}
		if (compareValueType != getErrorType(tc->types) && !isNumericType(compareValueType))
		{
			error(tc, (Node*)for_->compareValue, "Comparison value of for iterator must be a scalar");
		}

		if (for_->iteratorName.length)
		{
			insertSymbol(&for_->scope->symbols, for_->iteratorName, SYMBOL_VARIABLE, (Node*)statement, tc->file->handle);
		}

		resolveStatement(tc, for_->body);

		popScope(tc);
		tc->loopDepth--;
	}
	else if (statement->type == NODE_RETURN)
	{
		Return* return_ = (Return*)statement;

		if (!tc->currentFunction)
		{
			error(tc, (Node*)statement, "Cannot return outside of function");
		}
		else
		{
			Type* returnType = tc->currentFunction->functionType->function.returnType;

			if (return_->value)
			{
				Type* valueType = resolveExpression(tc, return_->value, returnType);
				if (valueType == &tc->types->errorType)
					return;

				if (!returnType)
				{
					error(tc, (Node*)return_->value, "Cannot return value of type '%.*s' from function without return value", valueType->name.length, valueType->name.ptr);
				}
				else if (!isAssignable(tc, valueType, isLValue(tc->globalScope, return_->value), returnType, &return_->value))
				{
					error(tc, (Node*)return_->value, "Cannot return value of type '%.*s' from function with return type '%.*s'", valueType->name.length, valueType->name.ptr, returnType->name.length, returnType->name.ptr);
				}
			}
			else
			{
				if (returnType)
				{
					error(tc, (Node*)return_, "Must return value of type '%.*s'", returnType->name.length, returnType->name.ptr);
				}
			}
		}
	}
	else if (statement->type == NODE_BREAK)
	{
		if (tc->loopDepth == 0)
		{
			error(tc, (Node*)statement, "Cannot break outside of a loop");
		}
	}
	else if (statement->type == NODE_CONTINUE)
	{
		if (tc->loopDepth == 0)
		{
			error(tc, (Node*)statement, "Cannot continue outside of a loop");
		}
	}
	else if (statement->type == NODE_DEFER)
	{
		Defer* defer = (Defer*)statement;

		if (!tc->currentFunction)
		{
			error(tc, (Node*)defer, "Cannot defer statement outside of function");
			return;
		}

		resolveStatement(tc, defer->body);
	}
	else if (statement->type == NODE_VARIABLE_DECLARATION)
	{
		VariableDeclaration* variableDeclaration = (VariableDeclaration*)statement;

		Type* variableType = resolveType(tc, variableDeclaration->variableType);

		for (int i = 0; i < variableDeclaration->numDeclarators; i++)
		{
			Symbol* symbol = lookupSymbol(&tc->currentScope->symbols, variableDeclaration->declarators[i].name, SYMBOL_VARIABLE);
			if (symbol)
			{
				error(tc, variableDeclaration->declarators[i].name, "Redeclaration of variable '%.*s'", variableDeclaration->declarators[i].name.length, variableDeclaration->declarators[i].name.ptr);
			}
			else
			{
				insertSymbol(&tc->currentScope->symbols, variableDeclaration->declarators[i].name, SYMBOL_VARIABLE, (Node*)statement, tc->file->handle);
			}

			if (variableDeclaration->declarators[i].value)
			{
				Type* initializerType = resolveExpression(tc, variableDeclaration->declarators[i].value, variableType);
				if (!isErrorType(initializerType))
				{
					if (variableType->typeKind == TYPE_REFERENCE)
					{
						if (compareTypes(initializerType, variableType->reference.elementType) && isLValue(tc->globalScope, variableDeclaration->declarators[i].value))
							insertImplicitCast(tc, &variableDeclaration->declarators[i].value, variableType);
						else
							error(tc, (Node*)variableDeclaration->declarators[i].value, "Cannot initialize reference of type '%.*s' with value of type '%.*s'", variableType->reference.elementType->name.length, variableType->reference.elementType->name.ptr, initializerType->name.length, initializerType->name.ptr);
					}
					else
					{
						if (!isAssignable(tc, initializerType, isLValue(tc->globalScope, variableDeclaration->declarators[i].value), variableType, &variableDeclaration->declarators[i].value))
							error(tc, (Node*)variableDeclaration->declarators[i].value, "Cannot initialize variable of type '%.*s' with value of type '%.*s'", variableType->name.length, variableType->name.ptr, initializerType->name.length, initializerType->name.ptr);
					}
				}
			}
			else
			{
				if (variableType->typeKind == TYPE_REFERENCE)
				{
					error(tc, (Node*)variableDeclaration->declarators[i].value, "Reference needs to be initialized");
				}
			}
		}
	}
	else if (statement->type == NODE_ASSIGNMENT)
	{
		Assignment* assignment = (Assignment*)statement;

		Type* expressionType = resolveExpression(tc, assignment->expression);
		Type* valueType = resolveExpression(tc, assignment->value, expressionType);

		if (expressionType != getErrorType(tc->types) && !isLValue(tc->globalScope, assignment->expression))
		{
			error(tc, (Node*)assignment->expression, "Cannot assign value to non-lvalue expression");
		}

		if (isErrorType(valueType))
			return;

		if (assignment->op == OPERATOR_ASSIGN)
		{
			if (!isAssignable(tc, valueType, isLValue(tc->globalScope, assignment->value), expressionType, &assignment->value))
				error(tc, (Node*)assignment->value, "Can't assign value of type '%.*s' to expression of type '%.*s'", valueType->name.length, valueType->name.ptr, expressionType->name.length, expressionType->name.ptr);
		}
		else if (assignment->op == OPERATOR_REF_ASSIGN)
		{
			if (compareTypes(valueType, expressionType->reference.elementType) && isLValue(tc->globalScope, assignment->value))
				insertImplicitCast(tc, &assignment->value, expressionType);
			else
				error(tc, (Node*)assignment->value, "Cannot change reference of type '%.*s' to value of type '%.*s'", expressionType->reference.elementType->name.length, expressionType->reference.elementType->name.ptr, valueType->name.length, valueType->name.ptr);
		}
		else
		{
			OperatorType op = assignmentOperatorToBinary(assignment->op);
			Type* resultType = typeCheckArithmeticOperator(tc, op, expressionType, valueType, assignment->value, expressionType, nullptr, &assignment->value);

			if (resultType != &tc->types->errorType && !isAssignable(tc, resultType, false, expressionType, nullptr))
			{
				error(tc, (Node*)statement, "Can't assign result of type '%.*s' to expression of type '%.*s'", resultType->name.length, resultType->name.ptr, expressionType->name.length, expressionType->name.ptr);
			}
		}
	}
	else if (statement->type == NODE_EXPRESSION_STATEMENT)
	{
		ExpressionStatement* expression = (ExpressionStatement*)statement;

		resolveExpression(tc, expression->expression);
	}
	else
	{
		SnekAssert(false);
	}
}

static Type* resolveField(TypeChecker* tc, Field* field)
{
	if (field->variableType)
	{
		return resolveType(tc, field->variableType);
	}
	else
	{
		return &tc->types->errorType;
	}
}

static Type* resolveParameter(TypeChecker* tc, Parameter* parameter)
{
	Type* paramType = resolveType(tc, parameter->paramType);
	SnekAssert(paramType->typeKind < TYPE_COUNT);
	if (parameter->variadic)
		paramType = getArrayType(tc->types, paramType, 0, tc->file);
	return paramType;
}

static void resolveStructType(TypeChecker* tc, Type* structType, Struct* struct_)
{
	int numFields = 0;
	int numOffsetFields = 0;

	int mark = tc->scratch->mark();

	for (int j = 0; j < struct_->numFields; j++)
	{
		resolveField(tc, struct_->fields[j]);
		for (int k = 0; k < struct_->fields[j]->numDeclarators; k++)
		{
			if (!struct_->fields[j]->declarators[k].hasOffset)
			{
				tc->scratch->add(struct_->fields[j]->variableType->inferredType);
				numFields++;
			}
		}
	}
	for (int j = 0; j < struct_->numFields; j++)
	{
		for (int k = 0; k < struct_->fields[j]->numDeclarators; k++)
		{
			if (struct_->fields[j]->declarators[k].hasOffset)
			{
				tc->scratch->add(struct_->fields[j]->variableType->inferredType);
				numOffsetFields++;
			}
		}
	}

	int mark2 = tc->scratch->mark();

	for (int j = 0; j < struct_->numFields; j++)
	{
		for (int k = 0; k < struct_->fields[j]->numDeclarators; k++)
		{
			if (!struct_->fields[j]->declarators[k].hasOffset)
			{
				if (struct_->fields[j]->declarators[k].name.length)
					tc->scratch->add(struct_->fields[j]->declarators[k].name);
				else
					tc->scratch->add(StringView{});
			}
		}
	}
	for (int j = 0; j < struct_->numFields; j++)
	{
		for (int k = 0; k < struct_->fields[j]->numDeclarators; k++)
		{
			if (struct_->fields[j]->declarators[k].hasOffset)
			{
				if (struct_->fields[j]->declarators[k].name.length)
					tc->scratch->add(struct_->fields[j]->declarators[k].name);
				else
					tc->scratch->add(StringView{});
			}
		}
	}

	int mark3 = tc->scratch->mark();

	for (int j = 0; j < struct_->numFields; j++)
	{
		for (int k = 0; k < struct_->fields[j]->numDeclarators; k++)
		{
			if (!struct_->fields[j]->declarators[k].hasOffset)
				tc->scratch->add(-1);
		}
	}
	for (int j = 0; j < struct_->numFields; j++)
	{
		for (int k = 0; k < struct_->fields[j]->numDeclarators; k++)
		{
			if (struct_->fields[j]->declarators[k].hasOffset)
				tc->scratch->add(struct_->fields[j]->declarators[k].offset);
		}
	}

	Type** fieldTypes = tc->scratch->getData<Type*>(mark);
	StringView* fieldNames = tc->scratch->getData<StringView>(mark2);
	int* fieldOffsets = tc->scratch->getData<int>(mark3);

	Type* parentType = nullptr;
	if (struct_->parentType)
	{
		parentType = resolveType(tc, struct_->parentType);

		if (parentType->typeKind == TYPE_STRUCT)
		{
			Struct* parentStruct = parentType->struct_.declaration;
			if (parentStruct->numChildTypes + 1 > parentStruct->maxChildTypes)
			{
				parentStruct->maxChildTypes = parentStruct->maxChildTypes == 0 ? 8 : parentStruct->maxChildTypes * 2;
				Struct** newChildTypes = tc->arena->alloc<Struct*>(parentStruct->maxChildTypes);
				memcpy(newChildTypes, parentStruct->childTypes, parentStruct->numChildTypes * sizeof(Struct*));
				parentStruct->childTypes = newChildTypes;
			}
			parentStruct->childTypes[parentStruct->numChildTypes++] = struct_;
		}
		else
		{
			error(tc, (Node*)struct_->parentType, "Cannot extend non-struct type '%.*s'", parentType->name.length, parentType->name.ptr);
		}
	}

	for (int i = 0; i < struct_->numVirtuals; i++)
	{
		Virtual* virtual_ = struct_->virtuals[i];
		if (Symbol* symbol = resolveSymbol(tc, virtual_->name, SYMBOL_FUNCTION_SET))
		{
			virtual_->symbol = symbol;
		}
		else
		{
			error(tc, (Node*)struct_, "Could not resolve virtual '%.*s.%.*s'", struct_->name.length, struct_->name.ptr, virtual_->name.length, virtual_->name.ptr);
		}
	}

	if (structType)
	{
		resolveNamedStructType(structType, numFields, numOffsetFields, fieldTypes, fieldNames, fieldOffsets, parentType, struct_->numVirtuals, tc->file);
	}

	tc->scratch->release(mark);
}

static Type* resolveFunctionType(TypeChecker* tc, Function* function, File* file)
{
	int mark = tc->scratch->mark();

	bool variadic = false;
	for (int j = 0; j < function->numParams; j++)
	{
		if (function->params[j])
		{
			Type* paramType = resolveParameter(tc, function->params[j]);
			tc->scratch->add(paramType);

			if (function->params[j]->variadic)
			{
				if (j == function->numParams - 1)
					variadic = true;
				else
				{
					error(tc, (Node*)function->params[j], "Only the last parameter can be declared as variadic");
				}
			}
		}
		else
		{
			tc->scratch->add(getErrorType(tc->types));
		}
	}

	Type* returnType = nullptr;
	if (function->value)
	{
		Function* lastFunction = tc->currentFunction;
		tc->currentFunction = function;

		if (function->returnType)
		{
			resolveType(tc, function->returnType);
			returnType = function->returnType->inferredType;
		}

		resolveExpression(tc, function->value, returnType);
		Type* valueType = function->value->inferredType;

		if (returnType)
		{
			if (!isAssignable(tc, valueType, isLValue(tc->globalScope, function->value), returnType, &function->value))
			{
				error(tc, (Node*)function->value, "Can't return value of type '%.*s' from function with return type '%.*s'", valueType->name.length, valueType->name.ptr, returnType->name.length, returnType->name.ptr);
			}
		}
		else
		{
			returnType = valueType;
		}

		tc->currentFunction = lastFunction;
	}
	else
	{
		if (function->returnType)
		{
			resolveType(tc, function->returnType);
			returnType = function->returnType->inferredType;
		}
	}

	Type* functionType = getFunctionType(tc->types, returnType, function->numParams, tc->scratch->getData<Type*>(mark), variadic, tc->file);

	tc->scratch->release(mark);

	return functionType;
}

void symbolResolution(TypeChecker* tc, File* file)
{
	tc->file = file;

	AST* ast = &file->ast;

	pushScope(tc, file->ast.fileScope);

	// Primitive global initializers
	for (int i = 0; i < ast->numGlobalVariables; i++)
	{
		GlobalVariable* globalVariable = ast->globalVariables[i];
		resolveType(tc, globalVariable->variableType);
		if (isPrimitiveType(globalVariable->variableType->typeKind))
		{
			for (int j = 0; j < globalVariable->numDeclarators; j++)
			{
				Expression* value = globalVariable->declarators[j].value;
				StringView name = globalVariable->declarators[j].name;
				if (value)
				{
					resolveExpression(tc, value, globalVariable->variableType->inferredType);

					if (value->inferredType != getErrorType(tc->types) && !isAssignable(tc, value->inferredType, isLValue(tc->globalScope, value), globalVariable->variableType->inferredType, &globalVariable->declarators[j].value))
					{
						error(tc, (Node*)value, "Can't assign value of type '%.*s' to global variable '%.*s' of type '%.*s'", value->inferredType->name.length, value->inferredType->name.ptr, name.length, name.ptr, globalVariable->variableType->inferredType->name.length, globalVariable->variableType->inferredType->name.ptr);
					}
					else if (value->inferredType != getErrorType(tc->types) && !isConstant(tc->globalScope, value))
					{
						error(tc, (Node*)value, "Global variable initializer must be a constant value");
					}
				}
				else if (globalVariable->storage & STORAGE_CONSTANT)
				{
					error(tc, (Node*)globalVariable, "Constant variable must have an initializer");
				}
			}
		}
	}

	for (int i = 0; i < ast->numStructs; i++)
	{
		Struct* struct_ = ast->structs[i];

		if (struct_->isGeneric)
			continue;

		resolveStructType(tc, struct_->structType, struct_);
	}

	for (int i = 0; i < ast->numUnions; i++)
	{
		Union* union_ = ast->unions[i];

		int mark = tc->scratch->mark();

		for (int j = 0; j < union_->numFields; j++)
		{
			resolveField(tc, union_->fields[j]);
			for (int k = 0; k < union_->fields[j]->numDeclarators; k++)
				tc->scratch->add(union_->fields[j]->variableType->inferredType);
		}

		Type** fieldTypes = tc->scratch->getData<Type*>(mark);
		int numFields = tc->scratch->count<Type*>(mark);

		int mark2 = tc->scratch->mark();

		for (int j = 0; j < union_->numFields; j++)
		{
			for (int k = 0; k < union_->fields[j]->numDeclarators; k++)
			{
				if (union_->fields[j]->declarators[k].name.length)
					tc->scratch->add(union_->fields[j]->declarators[k].name);
				else
					tc->scratch->add(StringView{});
			}
		}

		StringView* fieldNames = tc->scratch->getData<StringView>(mark2);

		resolveNamedUnionType(union_->unionType, numFields, fieldTypes, fieldNames, file);

		tc->scratch->release(mark);
	}

	for (int i = 0; i < ast->numTypedefs; i++)
	{
		Typedef* typedef_ = ast->typedefs[i];

		Type* aliasType = nullptr;
		if (typedef_->value) aliasType = resolveType(tc, typedef_->value);
		else aliasType = getVoidType(tc->types);

		resolveAliasType(typedef_->aliasType, aliasType);
	}

	for (int i = 0; i < ast->numFunctions; i++)
	{
		Function* function = ast->functions[i];
		if (function->isGeneric)
			continue;

		function->scope = pushScope(tc);

		for (int j = 0; j < function->numParams; j++)
		{
			if (function->params[j])
			{
				insertSymbol(&function->scope->symbols, function->params[j]->name, SYMBOL_VARIABLE, (Node*)function->params[j], file->handle);
			}
		}

		function->functionType = resolveFunctionType(tc, function, file);

		if (function->storage & (STORAGE_NOMANGLE | STORAGE_DLLEXPORT | STORAGE_DLLIMPORT | STORAGE_EXTERN))
			function->mangledName = copy(function->name);
		else
			function->mangledName = mangleFunctionName(tc->types, function->name, function->functionType, false, nullptr, 0, file, &file->arena);

		if (compareString(function->name, "main"))
		{
			Type* returnType = function->functionType->function.returnType;
			if (returnType && returnType->typeKind != TYPE_INT32)
			{
				error(tc, (Node*)function->returnType, "Main function must either return 'int' or nothing");
			}
			if (function->numParams != 0)
			{
				Type* paramType = function->params[0]->paramType->inferredType;
				if (function->numParams > 1 || paramType->typeKind != TYPE_ARRAY || paramType->array.size || paramType->array.elementType->typeKind != TYPE_STRING)
					error(tc, (Node*)function->params[0], "Main function must either have arguments (string[]) or none");
			}
		}

		popScope(tc);
	}

	for (int i = 0; i < ast->numMacros; i++)
	{
		Macro* macro = ast->macros[i];

	}

	popScope(tc);
}

void typeCheckFunctions(TypeChecker* tc, File* file)
{
	tc->file = file;

	pushScope(tc, file->ast.fileScope);

	AST* ast = &file->ast;

	// Non primitive global initializers
	for (int i = 0; i < ast->numGlobalVariables; i++)
	{
		GlobalVariable* globalVariable = ast->globalVariables[i];
		for (int j = 0; j < globalVariable->numDeclarators; j++)
		{
			Expression* value = globalVariable->declarators[j].value;
			StringView name = globalVariable->declarators[j].name;
			if (value && !isPrimitiveType(globalVariable->variableType->inferredType->typeKind))
			{
				resolveExpression(tc, value, globalVariable->variableType->inferredType);

				if (value->inferredType != getErrorType(tc->types) && !isAssignable(tc, value->inferredType, isLValue(tc->globalScope, value), globalVariable->variableType->inferredType, &globalVariable->declarators[j].value))
				{
					error(tc, (Node*)value, "Can't assign value of type '%.*s' to global variable '%.*s' of type '%.*s'", value->inferredType->name.length, value->inferredType->name.ptr, name.length, name.ptr, globalVariable->variableType->inferredType->name.length, globalVariable->variableType->inferredType->name.ptr);
				}
				else if (value->inferredType != getErrorType(tc->types) && !isConstant(tc->globalScope, value))
				{
					error(tc, (Node*)value, "Global variable initializer must be a constant value");
				}
			}
		}
	}

	for (int i = 0; i < ast->numFunctions; i++)
	{
		Function* function = ast->functions[i];
		if (function->isGeneric)
			continue;

		if (Symbol* existingSymbol = resolveSymbol(tc, function->name, SYMBOL_FUNCTION_SET))
		{
			for (int j = 0; j < existingSymbol->functionSet.count; j++)
			{
				Function* overload = existingSymbol->functionSet.overloads[j].declaration;
				if (overload == function)
					continue;
				if (existingSymbol->functionSet.overloads[j].file != file->handle)
					continue;
				else if (compareTypes(function->functionType, overload->functionType))
				{
					SourceLocation overloadLocation;
					getSourceLocation(getFileFromHandle(overload->symbol->file), (Node*)overload, &overloadLocation, nullptr);
					error(tc, function->name, "Function '%.*s' already defined at '%s:%d'", function->name.length, function->name.ptr, overloadLocation.filename, overloadLocation.line + 1);
					break;
				}
			}
		}

		if (!function->value)
		{
			Function* lastFunction = tc->currentFunction;
			tc->currentFunction = function;

			pushScope(tc, function->scope);

			for (int i = 0; i < function->numStatements; i++)
			{
				if (function->statements[i])
					resolveStatement(tc, function->statements[i]);
			}

			popScope(tc);

			tc->currentFunction = lastFunction;
		}
	}

	popScope(tc);
}
