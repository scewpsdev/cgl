#include "Codegen.h"

#include "File.h"
#include "Value.h"
#include "parser/AST.h"
#include "typechecker/TypeSystem.h"

#include <stdio.h>
#include <stdarg.h>


void initCodegen(Codegen* codegen, TypeSystem* types, Arena* globalArena, Scope* globalScope, char* outPath)
{
	codegen->types = types;
	codegen->arena = globalArena;
	codegen->globalScope = globalScope;
	codegen->outPath = outPath;

	initScratchBuffer(&codegen->scratch, 16);

	initCodeBuffer(&codegen->typesBuffer, codegen->arena, 1024);
	initCodeBuffer(&codegen->prototypesBuffer, codegen->arena, 1024);
	initCodeBuffer(&codegen->constantBuffer, codegen->arena, 1024);
	initCodeBuffer(&codegen->globalsBuffer, codegen->arena, 1024);
	initCodeBuffer(&codegen->functionsBuffer, codegen->arena, 1024);

	codegen->indentation = 0;
	codegen->lastLine = 0;
	codegen->nextGlobalID = 1;
	codegen->nextLocalID = 1;

	initTypeSet(&codegen->declaredTypes);
	initTypeSet(&codegen->declaredTypeStubs);
}

void destroyCodegen(Codegen* codegen)
{
	destroyTypeSet(&codegen->declaredTypes);
	destroyTypeSet(&codegen->declaredTypeStubs);
	destroyScratchBuffer(&codegen->scratch);
}

static void declareType(Codegen* codegen, Type* type);
static void emitType(Codegen* codegen, Type* type, CodeBuffer* buffer);
static Value emitExpression(Codegen* codegen, Expression* expression, CodeBuffer* buffer);

static Value createGlobalValue(Codegen* codegen, Type* type)
{
	Value value = {};
	value.type = type;
	snprintf(value.name, sizeof(value.name), "_G%d", codegen->nextGlobalID++);
	return value;
}

static void emitValue(CodeBuffer* buffer, Value value)
{
	if (value.isIdentifier)
	{
		emitString(buffer, value.identifier);
	}
	else
	{
		emitString(buffer, value.name);
	}
}

static void emitIndentation(Codegen* codegen, CodeBuffer* buffer)
{
	for (int i = 0; i < codegen->indentation; i++)
	{
		emitString(buffer, "\t");
	}
}

static void emitLocation(Codegen* codegen, CodeBuffer* buffer, int line, File* file)
{
	emitString(buffer, "#line ");
	emitInteger(buffer, line + 1);
	emitString(buffer, " \"");
	emitString(buffer, file->path);
	emitString(buffer, "\"\n");
}

static void newLine(Codegen* codegen, CodeBuffer* buffer)
{
	if (codegen->debugInfo)
	{
		int newLine = codegen->currentLine;
		if (newLine != codegen->lastLine + 1)
		{
			emitLocation(codegen, buffer, newLine, codegen->currentFile);
		}
		codegen->lastLine = newLine;
	}
	emitIndentation(codegen, buffer);
}

static Value createLocalValue(Codegen* codegen, Type* type)
{
	Value value = {};
	value.type = type;
	snprintf(value.name, sizeof(value.name), "_%d", codegen->nextLocalID++);
	return value;
}

static Value declareLocalValue(Codegen* codegen, Type* type, CodeBuffer* buffer)
{
	Value value = createLocalValue(codegen, type);

	newLine(codegen, buffer);
	if (type->typeKind == TYPE_POINTER)
	{
		emitType(codegen, type, buffer);
		emitString(buffer, " const ");
	}
	else if (type->typeKind == TYPE_STRUCT || type->typeKind == TYPE_UNION || type->typeKind == TYPE_ARRAY || type->typeKind == TYPE_STRING || type->typeKind == TYPE_ANY || type->typeKind == TYPE_OPTIONAL)
	{
		emitType(codegen, type, buffer);
		emitChar(buffer, ' ');
	}
	else
	{
		emitString(buffer, "const ");
		emitType(codegen, type, buffer);
		emitChar(buffer, ' ');
	}

	emitValue(buffer, value);
	emitChar(buffer, '=');

	return value;
}

static int emitValue(char* dst, Value value)
{
	if (value.isIdentifier)
	{
		if (dst) strncpy(dst, value.identifier.ptr, value.identifier.length);
		return value.identifier.length;
	}
	else
	{
		if (dst) strcpy(dst, value.name);
		return (int)strlen(value.name);
	}
}

static int emitType(char* dst, Type* type)
{
	if (type->typeKind == TYPE_STRUCT)
	{
		if (type->struct_.name.length)
		{
			if (dst)
			{
				strcpy(dst, "struct ");
				strncat(dst, type->mangledName.ptr, type->mangledName.length);
			}
			return 7 + type->mangledName.length;
		}
		else
		{
			if (dst) strncpy(dst, type->mangledName.ptr, type->mangledName.length);
			return type->mangledName.length;
		}
	}
	else if (type->typeKind == TYPE_UNION)
	{
		if (type->union_.name.length)
		{
			if (dst)
			{
				strcpy(dst, "union ");
				strncat(dst, type->union_.name.ptr, type->union_.name.length);
			}
			return 6 + type->union_.name.length;
		}
		else
		{
			if (dst) strncpy(dst, type->mangledName.ptr, type->mangledName.length);
			return type->mangledName.length;
		}
	}
	else if (type->typeKind == TYPE_ENUM)
	{
		if (dst)
		{
			strcpy(dst, "enum ");
			strncat(dst, type->enum_.name.ptr, type->enum_.name.length);
		}
		return 5 + type->enum_.name.length;
	}
	else if (type->typeKind == TYPE_ALIAS)
	{
		if (dst) strncpy(dst, type->alias.name.ptr, type->alias.name.length);
		return type->alias.name.length;
	}
	else if (type->typeKind == TYPE_POINTER)
	{
		int len = emitType(dst, type->pointer.elementType);
		if (dst) strcat(dst, "*");
		return 1 + len;
	}
	else if (type->typeKind == TYPE_OPTIONAL)
	{
		if (dst) strncpy(dst, type->mangledName.ptr, type->mangledName.length);
		return type->mangledName.length;
	}
	else if (type->typeKind == TYPE_FUNCTION)
	{
		if (dst) strncpy(dst, type->mangledName.ptr, type->mangledName.length);
		return type->mangledName.length;
	}
	else if (type->typeKind == TYPE_ARRAY)
	{
		if (dst) strncpy(dst, type->mangledName.ptr, type->mangledName.length);
		return type->mangledName.length;
	}
	else
	{
		if (dst) strncpy(dst, type->mangledName.ptr, type->mangledName.length);
		return type->mangledName.length;
	}
}

static int emitChar(char* dst, char c)
{
	if (dst) *dst = c;
	return 1;
}

static int emitString(char* dst, const char* str)
{
	if (dst) strcpy(dst, str);
	return (int)strlen(str);
}

static int emitOperator(char* dst, OperatorType op)
{
	if (op == OPERATOR_MULTIPLY)
		return emitChar(dst, '*');
	else if (op == OPERATOR_DIVIDE)
		return emitChar(dst, '/');
	else if (op == OPERATOR_MODULO)
		return emitChar(dst, '%');
	else if (op == OPERATOR_ADD)
		return emitChar(dst, '+');
	else if (op == OPERATOR_SUBTRACT)
		return emitChar(dst, '-');
	else if (op == OPERATOR_BITSHIFT_LEFT)
		return emitString(dst, "<<");
	else if (op == OPERATOR_BITSHIFT_RIGHT)
		return emitString(dst, ">>");
	else if (op == OPERATOR_LESS)
		return emitChar(dst, '<');
	else if (op == OPERATOR_LESS_EQUALS)
		return emitString(dst, "<=");
	else if (op == OPERATOR_GREATER)
		return emitChar(dst, '>');
	else if (op == OPERATOR_GREATER_EQUALS)
		return emitString(dst, ">=");
	else if (op == OPERATOR_EQUALS)
		return emitString(dst, "==");
	else if (op == OPERATOR_NOT_EQUALS)
		return emitString(dst, "!=");
	else if (op == OPERATOR_BITWISE_AND)
		return emitChar(dst, '&');
	else if (op == OPERATOR_BITWISE_XOR)
		return emitChar(dst, '^');
	else if (op == OPERATOR_BITWISE_OR)
		return emitChar(dst, '|');
	else if (op == OPERATOR_LOGICAL_AND)
		return emitString(dst, "&&");
	else if (op == OPERATOR_LOGICAL_OR)
		return emitString(dst, "||");
	else if (op == OPERATOR_ASSIGN)
		return emitChar(dst, '=');
	else if (op == OPERATOR_REF_ASSIGN)
		return emitChar(dst, '=');
	else if (op == OPERATOR_ADD_ASSIGN)
		return emitString(dst, "+=");
	else if (op == OPERATOR_SUBTRACT_ASSIGN)
		return emitString(dst, "-=");
	else if (op == OPERATOR_MULTIPLY_ASSIGN)
		return emitString(dst, "*=");
	else if (op == OPERATOR_DIVIDE_ASSIGN)
		return emitString(dst, "/=");
	else if (op == OPERATOR_MODULO_ASSIGN)
		return emitString(dst, "%=");
	else if (op == OPERATOR_BITSHIFT_LEFT_ASSIGN)
		return emitString(dst, "<<=");
	else if (op == OPERATOR_BITSHIFT_RIGHT_ASSIGN)
		return emitString(dst, ">>=");
	else if (op == OPERATOR_BITWISE_AND_ASSIGN)
		return emitString(dst, "&=");
	else if (op == OPERATOR_BITWISE_XOR_ASSIGN)
		return emitString(dst, "^=");
	else if (op == OPERATOR_BITWISE_OR_ASSIGN)
		return emitString(dst, "|=");
	else if (op == OPERATOR_LOGICAL_AND_ASSIGN)
		return emitString(dst, "&&=");
	else if (op == OPERATOR_LOGICAL_OR_ASSIGN)
		return emitString(dst, "||=");
	else
	{
		SnekAssert(false);
		return 0;
	}
}

static int stringWriteExpression(char* dst, const char* format, va_list args)
{
	int formatLen = (int)strlen(format);

	int len = 0;
	for (int i = 0; i < formatLen; i++)
	{
		char c = format[i];
		if (c == '#')
		{
			char insertType = format[++i];
			if (insertType == 'v')
			{
				Value value = va_arg(args, Value);
				len += emitValue(dst ? &dst[len] : nullptr, value);
			}
			else if (insertType == 't')
			{
				Type* type = va_arg(args, Type*);
				len += emitType(dst ? &dst[len] : nullptr, type);
			}
			else if (insertType == 'o')
			{
				// the cast from int is necessary on linux because uint8_t gets promoted to int when using var args
				OperatorType op = (OperatorType)va_arg(args, int);
				len += emitOperator(dst ? &dst[len] : nullptr, op);
			}
			else if (insertType == 's')
			{
				char* str = va_arg(args, char*);
				if (dst) strcpy(&dst[len], str);
				len += (int)strlen(str);
			}
			else if (insertType == 'S')
			{
				StringView str = va_arg(args, StringView);
				if (dst) strncpy(&dst[len], str.ptr, str.length);
				len += str.length;
			}
			else if (insertType == 'i')
			{
				int value = va_arg(args, int);
				if (dst) len += sprintf(&dst[len], "%d", value);
				else len += snprintf(nullptr, 0, "%d", value);
			}
			else if (insertType == 'l')
			{
				int64_t value = va_arg(args, int64_t);
				if (dst) len += sprintf(&dst[len], "%lld", value);
				else len += snprintf(nullptr, 0, "%lld", value);
			}
			else
			{
				SnekAssert(false);
			}
		}
		else
		{
			if (dst) dst[len] = c;
			len++;
		}
	}

	return len;
}

static Value getExpressionValueLValue(Codegen* codegen, CodeBuffer* buffer, Type* type, const char* format, ...)
{
	va_list args;
	va_start(args, format);

	int len = stringWriteExpression(nullptr, format, args);

	va_end(args);

	if (len < 32)
	{
		Value value = {};
		value.type = type;
		value.lvalue = true;

		va_start(args, format);
		stringWriteExpression(value.name, format, args);
		va_end(args);

		return value;
	}
	else
	{
		Value ptr = declareLocalValue(codegen, getPointerType(codegen->types, type, codegen->currentFile), buffer);

		emitChar(buffer, '&');

		va_start(args, format);
		buffer->count += stringWriteExpression(&buffer->data[buffer->count], format, args);
		va_end(args);

		emitString(buffer, ";\n");

		Value value = {};
		value.type = type;
		value.lvalue = true;
		sprintf(value.name, "(*%s)", ptr.name);

		return value;
	}
}

static Value getExpressionValue(Codegen* codegen, CodeBuffer* buffer, Type* type, const char* format, ...)
{
	va_list args;
	va_start(args, format);

	int len = stringWriteExpression(nullptr, format, args);

	va_end(args);

	if (len < 32)
	{
		Value value = {};
		value.type = type;

		va_start(args, format);
		stringWriteExpression(value.name, format, args);
		va_end(args);

		return value;
	}
	else
	{
		Value value = declareLocalValue(codegen, type, buffer);

		va_start(args, format);
		reserve(buffer, len);
		buffer->count += stringWriteExpression(&buffer->data[buffer->count], format, args);
		va_end(args);

		emitString(buffer, ";\n");

		return value;
	}
}

static void declareAnonymousStructType(Codegen* codegen, Type* type)
{
	if (codegen->declaredTypes.contains(type))
		return;

	codegen->declaredTypes.add(type);

	for (int i = 0; i < type->struct_.numFields; i++)
	{
		declareType(codegen, type->struct_.fieldTypes[i]);
	}

	CodeBuffer* buffer = &codegen->typesBuffer;

	int lastIndentation = codegen->indentation;
	codegen->indentation = 0;

	emitString(buffer, "struct ");
	emitString(buffer, type->mangledName);
	emitString(buffer, "{\n");

	codegen->indentation++;
	for (int i = 0; i < type->struct_.numFields; i++)
	{
		emitIndentation(codegen, buffer);
		emitType(codegen, type->struct_.fieldTypes[i], buffer);
		emitChar(buffer, ' ');
		if (type->struct_.fieldNames)
			emitString(buffer, type->struct_.fieldNames[i]);
		else
		{
			emitChar(buffer, '_');
			emitInteger(buffer, i);
		}
		emitString(buffer, ";\n");
	}
	codegen->indentation--;

	emitIndentation(codegen, buffer);
	emitString(buffer, "};\n");

	codegen->indentation = lastIndentation;
}

static void declareNamedStructStub(Codegen* codegen, Type* structType)
{
	if (codegen->declaredTypeStubs.contains(structType))
		return;

	codegen->declaredTypeStubs.add(structType);

	CodeBuffer* buffer = &codegen->typesBuffer;

	emitString(buffer, "struct ");
	emitString(buffer, structType->mangledName);
	emitString(buffer, ";\n");
}

static bool structIsVirtual(Type* structType)
{
	if (structType->struct_.numVirtuals > 0)
		return true;
	if (structType->struct_.parentType)
	{
		SnekAssert(structType->struct_.parentType->typeKind == TYPE_STRUCT);
		return structIsVirtual(structType->struct_.parentType);
	}
	return false;
}

static void declareNamedStruct(Codegen* codegen, Type* structType)
{
	if (codegen->declaredTypes.contains(structType))
		return;

	codegen->declaredTypes.add(structType);

	for (int i = 0; i < structType->struct_.numFields; i++)
	{
		declareType(codegen, structType->struct_.fieldTypes[i]);
	}

	CodeBuffer* buffer = &codegen->typesBuffer;

	int lastIndentation = codegen->indentation;
	codegen->indentation = 0;

	emitString(buffer, "struct ");
	emitString(buffer, structType->mangledName);
	emitString(buffer, "{\n");

	codegen->indentation++;

	if (structIsVirtual(structType))
	{
		emitIndentation(codegen, buffer);
		emitString(buffer, "unsigned int __type;\n");
	}

	if (structType->struct_.parentType)
	{
		Type* parentType = structType->struct_.parentType;

		declareType(codegen, parentType);

		for (int i = 0; i < parentType->struct_.numFields; i++)
		{
			if (parentType->struct_.fieldOffsets[i] == -1)
			{
				emitIndentation(codegen, buffer);
				emitType(codegen, parentType->struct_.fieldTypes[i], buffer);
				emitChar(buffer, ' ');
				emitString(buffer, parentType->struct_.fieldNames[i]);
				emitString(buffer, ";\n");
			}
		}
	}

	for (int i = 0; i < structType->struct_.numFields; i++)
	{
		if (structType->struct_.fieldOffsets[i] == -1)
		{
			emitIndentation(codegen, buffer);
			emitType(codegen, structType->struct_.fieldTypes[i], buffer);
			emitChar(buffer, ' ');
			emitString(buffer, structType->struct_.fieldNames[i]);
			emitString(buffer, ";\n");
		}
	}

	if (structType->struct_.numFields == 0)
	{
		emitIndentation(codegen, buffer);
		emitString(buffer, "unsigned char __placeholder;\n");
	}
	codegen->indentation--;

	emitIndentation(codegen, buffer);
	emitString(buffer, "};\n");

	codegen->indentation = lastIndentation;
}

static void declareAnonymousUnionType(Codegen* codegen, Type* type)
{
	if (codegen->declaredTypes.contains(type))
		return;

	codegen->declaredTypes.add(type);

	for (int i = 0; i < type->union_.numFields; i++)
	{
		declareType(codegen, type->union_.fieldTypes[i]);
	}

	CodeBuffer* buffer = &codegen->typesBuffer;

	int lastIndentation = codegen->indentation;
	codegen->indentation = 0;

	emitString(buffer, "union ");
	emitString(buffer, type->mangledName);
	emitString(buffer, "{\n");

	codegen->indentation++;
	for (int i = 0; i < type->union_.numFields; i++)
	{
		emitIndentation(codegen, buffer);
		emitType(codegen, type->union_.fieldTypes[i], buffer);
		emitChar(buffer, ' ');
		if (type->union_.fieldNames)
			emitString(buffer, type->union_.fieldNames[i]);
		else
		{
			emitChar(buffer, '_');
			emitInteger(buffer, i);
		}
		emitString(buffer, ";\n");
	}
	codegen->indentation--;

	emitIndentation(codegen, buffer);
	emitString(buffer, "};\n");

	codegen->indentation = lastIndentation;
}

static void declareNamedUnionStub(Codegen* codegen, Type* unionType)
{
	if (codegen->declaredTypeStubs.contains(unionType))
		return;

	codegen->declaredTypes.add(unionType);

	CodeBuffer* buffer = &codegen->typesBuffer;

	emitString(buffer, "union ");
	emitString(buffer, unionType->mangledName);
	emitString(buffer, ";\n");
}

static void declareNamedUnion(Codegen* codegen, Type* unionType)
{
	if (codegen->declaredTypes.contains(unionType))
		return;

	codegen->declaredTypes.add(unionType);

	for (int i = 0; i < unionType->union_.numFields; i++)
	{
		declareType(codegen, unionType->union_.fieldTypes[i]);
	}

	CodeBuffer* buffer = &codegen->typesBuffer;

	int lastIndentation = codegen->indentation;
	codegen->indentation = 0;

	emitString(buffer, "union ");
	emitString(buffer, unionType->mangledName);
	emitString(buffer, "{\n");

	codegen->indentation++;
	for (int i = 0; i < unionType->union_.numFields; i++)
	{
		emitIndentation(codegen, buffer);
		emitType(codegen, unionType->union_.fieldTypes[i], buffer);
		emitChar(buffer, ' ');
		emitString(buffer, unionType->union_.fieldNames[i]);
		emitString(buffer, ";\n");
	}
	codegen->indentation--;

	emitIndentation(codegen, buffer);
	emitString(buffer, "};\n");

	codegen->indentation = lastIndentation;
}

static void declareEnum(Codegen* codegen, Enum* enum_)
{
	if (codegen->declaredTypes.contains(enum_->enumType))
		return;

	codegen->declaredTypes.add(enum_->enumType);

	CodeBuffer* buffer = &codegen->typesBuffer;

	int lastIndentation = codegen->indentation;
	codegen->indentation = 0;

	declareType(codegen, enum_->enumType->enum_.valueType);

	emitString(buffer, "typedef ");
	emitType(codegen, enum_->enumType->enum_.valueType, buffer);
	emitChar(buffer, ' ');
	emitString(buffer, enum_->name);
	emitString(buffer, ";\n");

	/*
	emitString(buffer, "enum ");
	emitString(buffer, enum_->name);
	emitString(buffer, ":");
	emitType(codegen, enum_->enumType->enum_.valueType, buffer);
	emitString(buffer, "{\n");

	codegen->indentation++;
	for (int i = 0; i < enum_->numValues; i++)
	{
		emitIndentation(codegen, buffer);
		EnumValue* enumValue = enum_->values[i];
		emitString(buffer, enumValue->name);
		if (enumValue->value)
		{
			emitString(buffer, "=");

			int64_t intValue;
			constantFold(enumValue->value, &intValue);

			emitInteger(buffer, intValue);

			//Value value = emitExpression(codegen, enumValue->value, buffer);
			//emitValue(buffer, value);
		}
		emitString(buffer, ",\n");
	}
	codegen->indentation--;

	emitString(buffer, "};\n");
	*/

	codegen->indentation = lastIndentation;
}

static void declareTypedef(Codegen* codegen, Typedef* typedef_)
{
	if (codegen->declaredTypes.contains(typedef_->aliasType))
		return;

	codegen->declaredTypes.add(typedef_->aliasType);

	CodeBuffer* buffer = &codegen->typesBuffer;

	declareType(codegen, typedef_->value->inferredType);

	emitString(buffer, "typedef ");
	emitType(codegen, typedef_->value->inferredType, buffer);
	emitString(buffer, " ");
	emitString(buffer, typedef_->name);
	emitString(buffer, ";\n");
}

static void declareOptionalType(Codegen* codegen, Type* type)
{
	CodeBuffer* buffer = &codegen->typesBuffer;

	declareType(codegen, type->optional.elementType);

	emitString(buffer, "typedef struct{");
	emitType(codegen, type->optional.elementType, buffer);
	emitString(buffer, " value;u8 flag;}");
	emitString(buffer, type->mangledName);
	emitString(buffer, ";\n");
}

static void declareFunctionType(Codegen* codegen, Type* type)
{
	CodeBuffer* buffer = &codegen->typesBuffer;

	for (int i = 0; i < type->function.numParams; i++)
	{
		declareType(codegen, type->function.paramTypes[i]);
	}
	if (type->function.returnType)
		declareType(codegen, type->function.returnType);

	emitString(buffer, "typedef ");
	emitType(codegen, type->function.returnType ? type->function.returnType : &codegen->types->primitiveTypes[TYPE_VOID], buffer);
	emitString(buffer, "(*");
	emitString(buffer, type->mangledName);
	emitString(buffer, ")(");
	for (int i = 0; i < type->function.numParams; i++)
	{
		emitType(codegen, type->function.paramTypes[i], buffer);
		if (i < type->function.numParams - 1)
			emitChar(buffer, ',');
	}
	emitString(buffer, ");\n");
}

static void declareArrayType(Codegen* codegen, Type* type)
{
	CodeBuffer* buffer = &codegen->typesBuffer;

	declareType(codegen, type->array.elementType);

	emitString(buffer, "typedef struct{");
	if (type->array.size)
	{
		//emitString(buffer, "const ");
		emitType(codegen, type->array.elementType, buffer);
		emitString(buffer, " data[");
		emitInteger(buffer, type->array.size);
		emitString(buffer, "];}");
	}
	else
	{
		//emitString(buffer, "const ");
		emitType(codegen, type->array.elementType, buffer);
		emitString(buffer, "* data;u64 size;}");
	}
	emitString(buffer, type->mangledName);
	emitString(buffer, ";\n");
}

static void declareTypeStub(Codegen* codegen, Type* type)
{
	if (codegen->declaredTypeStubs.contains(type) || codegen->declaredTypes.contains(type))
		return;

	if (type->typeKind == TYPE_STRUCT)
	{
		//codegen->declaredTypeStubs.add(type);

		//if (type->struct_.name.length)
		declareNamedStructStub(codegen, type);
	}
	else if (type->typeKind == TYPE_UNION)
	{
		//codegen->declaredTypeStubs.add(type);

		//if (type->union_.name.length)
		declareNamedUnionStub(codegen, type);
	}
	else if (type->typeKind == TYPE_ENUM)
	{
	}
	else if (type->typeKind == TYPE_ALIAS)
	{
		declareTypedef(codegen, type->alias.declaration);
	}
}

static void declareType(Codegen* codegen, Type* type)
{
	if (codegen->declaredTypes.contains(type))
		return;

	if (type->typeKind == TYPE_STRUCT)
	{
		if (!type->struct_.name.length)
			declareAnonymousStructType(codegen, type);
		else
			declareNamedStruct(codegen, type);
	}
	else if (type->typeKind == TYPE_UNION)
	{
		if (!type->union_.name.length)
			declareAnonymousUnionType(codegen, type);
		else
			declareNamedUnion(codegen, type);
	}
	else if (type->typeKind == TYPE_ENUM)
	{
		declareEnum(codegen, type->enum_.declaration);
	}
	else if (type->typeKind == TYPE_ALIAS)
	{
		declareTypedef(codegen, type->alias.declaration);
	}
	else if (type->typeKind == TYPE_POINTER)
	{
		codegen->declaredTypes.add(type);

		declareTypeStub(codegen, type->pointer.elementType);

		//declarePointerType(codegen, type);
	}
	else if (type->typeKind == TYPE_OPTIONAL)
	{
		codegen->declaredTypes.add(type);

		declareType(codegen, type->optional.elementType);

		declareOptionalType(codegen, type);
	}
	else if (type->typeKind == TYPE_FUNCTION)
	{
		codegen->declaredTypes.add(type);

		if (type->function.returnType)
			declareTypeStub(codegen, type->function.returnType);
		for (int i = 0; i < type->function.numParams; i++)
		{
			declareTypeStub(codegen, type->function.paramTypes[i]);
		}

		declareFunctionType(codegen, type);
	}
	else if (type->typeKind == TYPE_ARRAY)
	{
		codegen->declaredTypes.add(type);

		declareType(codegen, type->array.elementType);

		declareArrayType(codegen, type);
	}
}

static void emitType(Codegen* codegen, Type* type, CodeBuffer* buffer)
{
	if (type->typeKind == TYPE_STRUCT)
	{
		/*
		if (type->struct_.name.length)
		{
			emitString(buffer, "struct ");
			emitString(buffer, type->struct_.name);
		}
		else
		*/
		{
			SnekAssert(codegen->declaredTypes.contains(type) || codegen->declaredTypeStubs.contains(type));

			emitString(buffer, "struct ");
			emitString(buffer, type->mangledName);
		}
	}
	else if (type->typeKind == TYPE_UNION)
	{
		/*
		if (type->union_.name.length)
		{
			emitString(buffer, "union ");
			emitString(buffer, type->union_.name);
		}
		else
		*/
		{
			SnekAssert(codegen->declaredTypes.contains(type) || codegen->declaredTypeStubs.contains(type));

			emitString(buffer, "union ");
			emitString(buffer, type->mangledName);
		}
	}
	else if (type->typeKind == TYPE_ENUM)
	{
		emitType(codegen, type->enum_.valueType, buffer);
		//emitString(buffer, "enum ");
		//emitString(buffer, type->enum_.name);
	}
	else if (type->typeKind == TYPE_ALIAS)
	{
		emitString(buffer, type->alias.name);
	}
	else if (type->typeKind == TYPE_POINTER)
	{
		emitType(codegen, type->pointer.elementType, buffer);
		emitChar(buffer, '*');
	}
	else if (type->typeKind == TYPE_OPTIONAL)
	{
		SnekAssert(codegen->declaredTypes.contains(type));

		emitString(buffer, type->mangledName);
	}
	else if (type->typeKind == TYPE_REFERENCE)
	{
		emitType(codegen, type->reference.elementType, buffer);
		emitChar(buffer, '*');
	}
	else if (type->typeKind == TYPE_FUNCTION)
	{
		SnekAssert(codegen->declaredTypes.contains(type));

		emitString(buffer, type->mangledName);
	}
	else if (type->typeKind == TYPE_ARRAY)
	{
		SnekAssert(codegen->declaredTypes.contains(type));

		emitString(buffer, type->mangledName);
	}
	else
	{
		emitString(buffer, type->mangledName);
	}
}

static void declareGlobalVariable(Codegen* codegen, GlobalVariable* globalVariable, CodeBuffer* buffer)
{
	for (int i = 0; i < globalVariable->numDeclarators; i++)
	{
		VariableDeclarator* declarator = &globalVariable->declarators[i];
		emitString(buffer, "extern ");
		if (globalVariable->storage & STORAGE_CONSTANT)
			emitString(buffer, "const ");
		emitType(codegen, globalVariable->variableType->inferredType, buffer);
		emitChar(buffer, ' ');
		emitString(buffer, declarator->name);
		emitString(buffer, ";\n");
	}
}

static void declareFunction(Codegen* codegen, Function* function, CodeBuffer* buffer)
{
	if (function->functionType->function.returnType)
		declareType(codegen, function->functionType->function.returnType);
	for (int i = 0; i < function->functionType->function.numParams; i++)
		declareType(codegen, function->functionType->function.paramTypes[i]);

	if (function->storage & STORAGE_DLLIMPORT)
		emitString(buffer, "DLLIMPORT ");
	else if (function->storage & STORAGE_DLLEXPORT)
		emitString(buffer, "DLLEXPORT ");

	emitString(buffer, "extern ");

	emitType(codegen, function->functionType->function.returnType ? function->functionType->function.returnType : &codegen->types->primitiveTypes[TYPE_VOID], buffer);
	emitChar(buffer, ' ');
	emitString(buffer, function->mangledName);
	emitChar(buffer, '(');
	for (int i = 0; i < function->functionType->function.numParams; i++)
	{
		emitType(codegen, function->functionType->function.paramTypes[i], buffer);

		if (function->params[i]->name.length)
		{
			emitChar(buffer, ' ');
			emitString(buffer, function->params[i]->name);
		}

		if (i < function->functionType->function.numParams - 1)
			emitChar(buffer, ',');
	}
	emitString(buffer, ");\n");
}

static void emitOperator(CodeBuffer* buffer, OperatorType op)
{
	int len = emitOperator((char*)nullptr, op);

	if (op == OPERATOR_MULTIPLY)
		emitChar(buffer, '*');
	else if (op == OPERATOR_DIVIDE)
		emitChar(buffer, '/');
	else if (op == OPERATOR_MODULO)
		emitChar(buffer, '%');
	else if (op == OPERATOR_ADD)
		emitChar(buffer, '+');
	else if (op == OPERATOR_SUBTRACT)
		emitChar(buffer, '-');
	else if (op == OPERATOR_BITSHIFT_LEFT)
		emitString(buffer, "<<");
	else if (op == OPERATOR_BITSHIFT_RIGHT)
		emitString(buffer, ">>");
	else if (op == OPERATOR_LESS)
		emitChar(buffer, '<');
	else if (op == OPERATOR_LESS_EQUALS)
		emitString(buffer, "<=");
	else if (op == OPERATOR_GREATER)
		emitChar(buffer, '>');
	else if (op == OPERATOR_GREATER_EQUALS)
		emitString(buffer, ">=");
	else if (op == OPERATOR_EQUALS)
		emitString(buffer, "==");
	else if (op == OPERATOR_NOT_EQUALS)
		emitString(buffer, "!=");
	else if (op == OPERATOR_BITWISE_AND)
		emitChar(buffer, '&');
	else if (op == OPERATOR_BITWISE_XOR)
		emitChar(buffer, '^');
	else if (op == OPERATOR_BITWISE_OR)
		emitChar(buffer, '|');
	else if (op == OPERATOR_LOGICAL_AND)
		emitString(buffer, "&&");
	else if (op == OPERATOR_LOGICAL_OR)
		emitString(buffer, "||");
	else if (op == OPERATOR_ASSIGN)
		emitChar(buffer, '=');
	else if (op == OPERATOR_REF_ASSIGN)
		emitChar(buffer, '=');
	else if (op == OPERATOR_ADD_ASSIGN)
		emitString(buffer, "+=");
	else if (op == OPERATOR_SUBTRACT_ASSIGN)
		emitString(buffer, "-=");
	else if (op == OPERATOR_MULTIPLY_ASSIGN)
		emitString(buffer, "*=");
	else if (op == OPERATOR_DIVIDE_ASSIGN)
		emitString(buffer, "/=");
	else if (op == OPERATOR_MODULO_ASSIGN)
		emitString(buffer, "%=");
	else if (op == OPERATOR_BITSHIFT_LEFT_ASSIGN)
		emitString(buffer, "<<=");
	else if (op == OPERATOR_BITSHIFT_RIGHT_ASSIGN)
		emitString(buffer, ">>=");
	else if (op == OPERATOR_BITWISE_AND_ASSIGN)
		emitString(buffer, "&=");
	else if (op == OPERATOR_BITWISE_XOR_ASSIGN)
		emitString(buffer, "^=");
	else if (op == OPERATOR_BITWISE_OR_ASSIGN)
		emitString(buffer, "|=");
	else if (op == OPERATOR_LOGICAL_AND_ASSIGN)
		emitString(buffer, "&&=");
	else if (op == OPERATOR_LOGICAL_OR_ASSIGN)
		emitString(buffer, "||=");
	else
	{
		SnekAssert(false);
	}
}

static void emitExpressionConstant(Codegen* codegen, Expression* expression, CodeBuffer* buffer);

static Value emitCall(Codegen* codegen, Value operand, Type* functionType, int numArgs, Value* args, bool memberFunction, Value memberFunctionInstance, CodeBuffer* buffer)
{
	Value variadicArgs = {};
	if (functionType->function.variadic)
	{
		int numVariadicArgs = numArgs - functionType->function.numParams + 1;

		SnekAssert(functionType->function.paramTypes[functionType->function.numParams - 1]->typeKind == TYPE_ARRAY);
		Type* variadicType = functionType->function.paramTypes[functionType->function.numParams - 1]->array.elementType;

		if (numVariadicArgs == 1
			&& args[functionType->function.numParams - 1].type->typeKind == TYPE_ARRAY
			&& compareTypes(args[functionType->function.numParams - 1].type->array.elementType, variadicType))
		{
			variadicArgs = args[functionType->function.numParams - 1];
		}
		else
		{
			Value argsData = createLocalValue(codegen, nullptr);

			newLine(codegen, buffer);
			//emitString(buffer, "const "); statically sized array is already constant by default
			emitType(codegen, variadicType, buffer);
			emitChar(buffer, ' ');
			emitValue(buffer, argsData);
			emitChar(buffer, '[');
			emitInteger(buffer, numVariadicArgs);
			emitString(buffer, "]={");

			for (int i = 0; i < numVariadicArgs; i++)
			{
				Value variadicArg = args[functionType->function.numParams - 1 + i];
				emitValue(buffer, variadicArg);
				if (i < numVariadicArgs - 1)
					emitChar(buffer, ',');
			}

			emitString(buffer, "};\n");

			variadicArgs = declareLocalValue(codegen, getArrayType(codegen->types, variadicType, 0, codegen->currentFile), buffer);
			emitChar(buffer, '{');
			emitString(buffer, argsData.name);
			emitChar(buffer, ',');
			emitInteger(buffer, numVariadicArgs);
			emitString(buffer, "};\n");
		}
	}

	Value result = {};
	if (functionType->function.returnType)
		result = declareLocalValue(codegen, functionType->function.returnType, buffer);
	else
		newLine(codegen, buffer);

	emitValue(buffer, operand);
	emitChar(buffer, '(');

	if (memberFunction)
	{
		emitValue(buffer, memberFunctionInstance);
		if (numArgs > 0 || functionType->function.variadic)
			emitChar(buffer, ',');
	}

	int argOffset = memberFunction ? 1 : 0;
	for (int i = 0; i < numArgs; i++)
	{
		if (functionType->function.variadic && i + argOffset == functionType->function.numParams - 1)
		{
			break;
		}
		else
		{
			emitValue(buffer, args[i]);
		}

		if (i + argOffset < functionType->function.numParams - 1)
			emitChar(buffer, ',');
	}
	if (functionType->function.variadic) {
		emitValue(buffer, variadicArgs);
	}

	emitString(buffer, ");\n");

	return result;
}

static bool structHasVirtual(Struct* struct_, Symbol* symbol)
{
	for (int i = 0; i < struct_->numVirtuals; i++)
	{
		if (struct_->virtuals[i]->symbol == symbol)
			return true;
	}
	return false;
}

static void virtualCall(Codegen* codegen, Struct* struct_, Symbol* overloads, int numArgs, Value* args, Type* returnType, Value memberFunctionInstance, Value returnValue, CodeBuffer* buffer)
{
	for (int i = 0; i < struct_->numChildTypes; i++)
	{
		virtualCall(codegen, struct_->childTypes[i], overloads, numArgs, args, returnType, memberFunctionInstance, returnValue, buffer);
	}

	for (int i = 0; i < overloads->functionSet.count; i++)
	{
		FunctionOverload* overload = &overloads->functionSet.overloads[i];
		Type* overloadType = overload->declaration->functionType;
		if (overloadType->function.numParams == numArgs + 1 || overloadType->function.variadic && overloadType->function.numParams <= numArgs + 1 - 1)
		{
			Type* firstParamType = overloadType->function.paramTypes[0];
			if (compareTypes(firstParamType, struct_->structType)
				|| firstParamType->typeKind == TYPE_POINTER && compareTypes(firstParamType->pointer.elementType, struct_->structType))
			{
				bool argTypesMatch = true;
				if (!compareTypes(returnType, overloadType->function.returnType))
					argTypesMatch = false;
				for (int j = 0; j < numArgs; j++)
				{
					int paramIdx = j + 1;
					if (paramIdx < overloadType->function.numParams)
					{
						Type* argType = args[j].type;
						Type* paramType = overloadType->function.paramTypes[paramIdx];
						if (!compareTypes(argType, paramType))
						{
							argTypesMatch = false;
							break;
						}
					}
				}

				if (argTypesMatch)
				{
					emitIndentation(codegen, buffer);
					emitString(buffer, "case ");
					uint32_t typeId = hash(struct_->structType->mangledName);
					emitInteger(buffer, typeId);
					emitString(buffer, ":\n");
					codegen->indentation++;

					Value operand = {};
					operand.type = overloadType;
					operand.isIdentifier = true;
					operand.identifier = overload->declaration->mangledName;

					Value instance = memberFunctionInstance;
					if (!compareTypes(firstParamType, memberFunctionInstance.type))
					{
						instance = declareLocalValue(codegen, firstParamType, buffer);
						emitString(buffer, "(");
						emitType(codegen, firstParamType, buffer);
						emitString(buffer, ")");
						emitValue(buffer, memberFunctionInstance);
						emitString(buffer, ";\n");
					}

					Value result = emitCall(codegen, operand, overloadType, numArgs, args, true, instance, buffer);
					if (returnType)
					{
						emitIndentation(codegen, buffer);
						emitValue(buffer, returnValue);
						emitString(buffer, "=");
						emitValue(buffer, result);
					}

					emitIndentation(codegen, buffer);
					emitString(buffer, "break;\n");
					codegen->indentation--;
					// if matching, insert case
				}
			}
		}
	}
}

static Function* getGenericFunctionInstance(Function* function, Type** genericArgs, int numGenericArgs)
{
	uint64_t hash = hashGenericArgs(genericArgs, numGenericArgs);
	if (Function** genericInstance = getEntry(&function->genericInstances, hash))
		return *genericInstance;
	return nullptr;
}

static Value emitExpression(Codegen* codegen, Expression* expression, CodeBuffer* buffer)
{
	if (expression->type == NODE_INT_LITERAL)
	{
		IntLiteral* intLiteral = (IntLiteral*)expression;

		Value value = {};
		value.type = expression->inferredType;

		SnekAssert(isIntegerType(expression->inferredType));

		if (intLiteral->negative)
			strcat(value.name, "-");

		if (intLiteral->base == 2)
		{
			strcat(value.name, "0b");

			uint64_t tmp = intLiteral->intValue;
			while (tmp)
			{
				int digit = tmp % 2;
				size_t len = strlen(value.name);
				value.name[len] = '0' + digit;
				value.name[len + 1] = 0;
				tmp /= 2;
			}
		}
		else if (intLiteral->base == 8)
		{
			snprintf(value.name + strlen(value.name), sizeof(value.name) - strlen(value.name), "0%llo", intLiteral->intValue);
		}
		else if (intLiteral->base == 16)
		{
			snprintf(value.name + strlen(value.name), sizeof(value.name) - strlen(value.name), "0x%llx", intLiteral->intValue);
		}
		else
		{
			snprintf(value.name + strlen(value.name), sizeof(value.name) - strlen(value.name), "%llu", intLiteral->intValue);
		}

		if (expression->inferredType->typeKind == TYPE_INT64 || expression->inferredType->typeKind == TYPE_UINT64)
			strcat(value.name, "ll");
		if (isUnsignedType(expression->inferredType))
			strcat(value.name, "u");

		return value;
	}
	else if (expression->type == NODE_FLOAT_LITERAL)
	{
		FloatLiteral* floatLiteral = (FloatLiteral*)expression;

		Value value = {};
		value.type = expression->inferredType;
		value.isIdentifier = true;
		value.identifier = floatLiteral->value;
		return value;
	}
	else if (expression->type == NODE_STRING_LITERAL)
	{
		StringLiteral* stringLiteral = (StringLiteral*)expression;

		Value ptr = createGlobalValue(codegen, nullptr);

		emitString(&codegen->constantBuffer, "static i8* const ");
		emitValue(&codegen->constantBuffer, ptr);
		emitString(&codegen->constantBuffer, "=\"");
		emitString(&codegen->constantBuffer, stringLiteral->value);
		emitString(&codegen->constantBuffer, "\";\n");

		if (expression->inferredType->typeKind == TYPE_STRING)
		{
			Value value = declareLocalValue(codegen, getStringType(codegen->types), buffer);
			emitString(buffer, "(string){");
			emitValue(buffer, ptr);
			emitString(buffer, ",");
			emitInteger(buffer, stringLiteral->value.length);
			emitString(buffer, "};\n");
			return value;

			//Value value = getExpressionValue(codegen, buffer, getStringType(codegen->types), "(string){#v,#i}", ptr, stringLiteral->value.length);
			//return value;

			Value str = declareLocalValue(codegen, &codegen->types->primitiveTypes[TYPE_STRING], buffer);

			emitChar(buffer, '{');
			emitValue(buffer, ptr);
			emitChar(buffer, ',');
			emitInteger(buffer, stringLiteral->value.length);
			emitString(buffer, "};\n");

			return str;
		}
		else
		{
			return ptr;
		}
	}
	else if (expression->type == NODE_CHAR_LITERAL)
	{
		CharLiteral* charLiteral = (CharLiteral*)expression;
		Value value = {};
		value.type = expression->inferredType;
		snprintf(value.name, sizeof(value.name), "'%.*s'", charLiteral->value.length, charLiteral->value.ptr);
		return value;
	}
	else if (expression->type == NODE_TRUE)
	{
		Value value = {};
		value.type = expression->inferredType;
		strcat(value.name, "true");
		return value;
	}
	else if (expression->type == NODE_FALSE)
	{
		Value value = {};
		value.type = expression->inferredType;
		strcat(value.name, "false");
		return value;
	}
	else if (expression->type == NODE_NULL_LITERAL)
	{
		if (expression->inferredType->typeKind == TYPE_POINTER)
		{
			Value value = {};
			value.type = expression->inferredType;
			strcat(value.name, "0");
			return value;
		}
		else
		{
			return getExpressionValue(codegen, buffer, expression->inferredType, "(#t){0}", expression->inferredType);
		}
	}
	else if (expression->type == NODE_SIZEOF)
	{
		Sizeof* sizeof_ = (Sizeof*)expression;

		declareType(codegen, sizeof_->expressionType);

		Value value = getExpressionValue(codegen, buffer, sizeof_->inferredType, "(u64)sizeof(#t)", sizeof_->expressionType);
		return value;

		/*
		Value value = declareLocalValue(codegen, sizeof_->inferredType, buffer);
		emitString(buffer, "(u64)sizeof(");
		emitType(codegen, sizeof_->expressionType, buffer);
		emitString(buffer, ");\n");

		return value;
		*/
	}
	else if (expression->type == NODE_IDENTIFIER)
	{
		Identifier* identifier = (Identifier*)expression;

		Symbol* symbol = getIdentifierSymbol(codegen->globalScope, identifier);
		if (!symbol)
		{
			// identifier is a namespace not a symbol
		}
		else if (symbol->type == SYMBOL_VARIABLE)
		{
			Node* declaration = symbol->declaration;
			if (declaration->type == NODE_GLOBAL_VARIABLE)
			{
				GlobalVariable* globalVariable = &declaration->globalVariable;
				bool isConstant = globalVariable->storage & STORAGE_CONSTANT;

				if (isConstant)
				{
					VariableDeclarator* declarator = getDeclarator(globalVariable, identifier->name);
					SnekAssert(declarator->value);

					return emitExpression(codegen, declarator->value, buffer);
				}
				else
				{
					if (symbol->file != codegen->currentFile->handle)
					{
						if (!codegen->declaredVariables.contains(globalVariable))
						{
							declareGlobalVariable(codegen, globalVariable, &codegen->globalsBuffer);
							codegen->declaredVariables.add(globalVariable);
						}
					}

					Value value = getExpressionValue(codegen, buffer, expression->inferredType, "__globals->#S", identifier->name);
					value.lvalue = true;
					return value;
				}
			}
			else if (declaration->type == NODE_VARIABLE_DECLARATION)
			{
				VariableDeclaration* variable = &declaration->variableDeclaration;
				bool isConstant = variable->storage & STORAGE_CONSTANT;

				if (isConstant)
				{
					VariableDeclarator* declarator = getDeclarator(variable, identifier->name);
					SnekAssert(declarator->value);

					return emitExpression(codegen, declarator->value, buffer);
				}
			}
		}
		else if (symbol->type == SYMBOL_TYPE)
		{
		}
		else if (symbol->type == SYMBOL_FUNCTION_SET)
		{
			SnekAssert(identifier->functionOverloadID != -1);
			Function* function = symbol->functionSet.overloads[identifier->functionOverloadID].declaration;

			if (function->isGeneric)
			{
				SnekAssert(identifier->isGeneric);
				Function* genericInstance = getGenericFunctionInstance(function, identifier->genericArgs, identifier->numGenericArgs);

				if (!codegen->declaredFunctions.contains(genericInstance))
				{
					declareFunction(codegen, genericInstance, &codegen->prototypesBuffer);
					codegen->declaredFunctions.add(genericInstance);
				}

				Value value = {};
				value.type = expression->inferredType;
				value.isIdentifier = true;
				value.identifier = genericInstance->mangledName;

				return value;
			}
			else
			{
				if (symbol->file != codegen->currentFile->handle)
				{
					if (!codegen->declaredFunctions.contains(function))
					{
						declareFunction(codegen, function, &codegen->prototypesBuffer);
						codegen->declaredFunctions.add(function);
					}
				}

				Value value = {};
				value.type = expression->inferredType;
				value.isIdentifier = true;
				value.identifier = function->mangledName;

				return value;
			}
		}
		else if (symbol->type == SYMBOL_MACRO)
		{
		}

		Value value = {};
		value.type = expression->inferredType;
		value.lvalue = true;
		value.isIdentifier = true;
		value.identifier = identifier->name;

		return value;
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* member = (MemberAccess*)expression;

		Value operand = emitExpression(codegen, member->operand, buffer);
		Type* operandType = member->operand->inferredType;

		if (Symbol* symbol = getMemberAccessSymbol(codegen->globalScope, member))
		{
			SnekAssert(member->functionOverloadID != -1);
			Function* function = symbol->functionSet.overloads[member->functionOverloadID].declaration;

			if (function->isGeneric)
			{
				SnekAssert(member->isGeneric);
				Function* genericInstance = getGenericFunctionInstance(function, member->genericArgs, member->numGenericArgs);

				if (!member->functionNameSpace)
				{
					SnekAssert(genericInstance->numParams > 0 && genericInstance->params[0]->paramType->inferredType->typeKind == TYPE_POINTER);
					if (operand.lvalue && compareTypes(operand.type, genericInstance->params[0]->paramType->inferredType->pointer.elementType))
					{
						operand = getExpressionValue(codegen, buffer, genericInstance->params[0]->paramType->inferredType, "&#v", operand);
					}

					member->memberFunctionInstance = operand;
				}

				if (!codegen->declaredFunctions.contains(genericInstance))
				{
					declareFunction(codegen, genericInstance, &codegen->prototypesBuffer);
					codegen->declaredFunctions.add(genericInstance);
				}

				Value value = {};
				value.type = expression->inferredType;
				value.isIdentifier = true;
				value.identifier = genericInstance->mangledName;

				return value;
			}
			else
			{
				if (!member->functionNameSpace)
				{
					SnekAssert(function->numParams > 0);
					Type* firstParamType = function->params[0]->paramType->inferredType;
					if (operand.lvalue && firstParamType->typeKind == TYPE_POINTER && compareTypes(operand.type, firstParamType->pointer.elementType))
					{
						operand = getExpressionValue(codegen, buffer, firstParamType, "&#v", operand);
					}
					else if (compareTypes(operand.type, firstParamType))
					{
						operand = getExpressionValue(codegen, buffer, firstParamType, "#v", operand);
					}
					else
					{
						SnekAssert(false);
					}

					member->memberFunctionInstance = operand;
				}

				if (symbol->file != codegen->currentFile->handle)
				{
					if (!codegen->declaredFunctions.contains(function))
					{
						declareFunction(codegen, function, &codegen->prototypesBuffer);
						codegen->declaredFunctions.add(function);
					}
				}

				Value value = {};
				value.type = expression->inferredType;
				value.isIdentifier = true;
				value.identifier = function->mangledName;

				return value;
			}
		}

		bool pointer = operandType->typeKind == TYPE_POINTER;
		if (pointer)
			operandType = operandType->pointer.elementType;

		if (operandType->typeKind == TYPE_STRUCT)
		{
			int offset = operandType->struct_.fieldOffsets[member->index];
			if (offset == -1)
			{
				Type* ptrType = getPointerType(codegen->types, member->inferredType, codegen->currentFile);
				StringView fieldName = operandType->struct_.fieldNames[member->index];

				return getExpressionValueLValue(codegen, buffer, member->inferredType, pointer ? "#v->#S" : "#v.#S", operand, fieldName);

				Value ptr = declareLocalValue(codegen, ptrType, buffer);
				emitChar(buffer, '&');
				emitValue(buffer, operand);
				emitChar(buffer, '.');
				emitString(buffer, fieldName);
				emitString(buffer, ";\n");

				Value result = {};
				result.type = member->inferredType;
				result.lvalue = true;
				snprintf(result.name, sizeof(result.name), "(*%s)", ptr.name);

				return result;
			}
			else
			{
				Type* ptrType = getPointerType(codegen->types, member->inferredType, codegen->currentFile);
				Value ptr = declareLocalValue(codegen, ptrType, buffer);

				emitChar(buffer, '(');
				emitType(codegen, ptrType, buffer);
				emitString(buffer, ")((i8*)&");
				emitValue(buffer, operand);
				emitChar(buffer, '+');
				emitInteger(buffer, offset);
				emitString(buffer, ");\n");

				Value result = {};
				result.type = member->inferredType;
				result.lvalue = true;
				snprintf(result.name, sizeof(result.name), "(*%s)", ptr.name);

				return result;
			}
		}
		else if (operandType->typeKind == TYPE_UNION)
		{
			Type* ptrType = getPointerType(codegen->types, member->inferredType, codegen->currentFile);
			StringView fieldName = operandType->union_.fieldNames[member->index];

			Value value = getExpressionValueLValue(codegen, buffer, member->inferredType, "#v.#S", operand, fieldName);
			return value;

			Value ptr = declareLocalValue(codegen, ptrType, buffer);
			emitChar(buffer, '&');
			emitValue(buffer, operand);
			emitChar(buffer, '.');
			emitString(buffer, fieldName);
			emitString(buffer, ";\n");

			Value result = {};
			result.type = member->inferredType;
			result.lvalue = true;
			snprintf(result.name, sizeof(result.name), "(*%s)", ptr.name);

			return result;
		}
		else if (operandType->typeKind == TYPE_STRING)
		{
			if (member->index == 0)
			{
				Value value = getExpressionValue(codegen, buffer, member->inferredType, "#v.data", operand);
				return value;

				Value data = declareLocalValue(codegen, member->inferredType, buffer);
				emitValue(buffer, operand);
				emitString(buffer, ".data;\n");

				return data;
			}
			else if (member->index == 1)
			{
				Value value = getExpressionValue(codegen, buffer, member->inferredType, "#v.size", operand);
				return value;

				Value length = declareLocalValue(codegen, member->inferredType, buffer);
				emitValue(buffer, operand);
				emitString(buffer, ".size;\n");

				return length;
			}
			else
			{
				SnekAssert(false);
				return {};
			}
		}
		else if (operandType->typeKind == TYPE_ARRAY)
		{
			if (member->index == 0)
			{
				Value value = getExpressionValue(codegen, buffer, member->inferredType, "#v.data", operand);
				return value;

				Value data = declareLocalValue(codegen, member->inferredType, buffer);
				emitValue(buffer, operand);
				emitString(buffer, ".data;\n");

				return data;
			}
			else if (member->index == 1)
			{
				if (operandType->array.size)
				{
					Value value = {};
					value.type = member->inferredType;
					snprintf(value.name, sizeof(value.name), "%llu", operandType->array.size);

					return value;
				}
				else
				{
					Value value = getExpressionValue(codegen, buffer, member->inferredType, "#v.size", operand);
					return value;

					Value length = declareLocalValue(codegen, member->inferredType, buffer);
					emitValue(buffer, operand);
					emitString(buffer, ".size;\n");

					return length;
				}
			}
			else
			{
				SnekAssert(false);
				return {};
			}
		}
		else if (operandType->typeKind == TYPE_ANY)
		{
			if (member->index == 0)
			{
				Value value = getExpressionValue(codegen, buffer, member->inferredType, "#v.ptr", operand);
				return value;

				Value type = declareLocalValue(codegen, member->inferredType, buffer);
				emitValue(buffer, operand);
				emitString(buffer, ".ptr;\n");

				return type;
			}
			else if (member->index == 1)
			{
				Value value = getExpressionValue(codegen, buffer, member->inferredType, "#v.type", operand);
				return value;

				Value type = declareLocalValue(codegen, member->inferredType, buffer);
				emitValue(buffer, operand);
				emitString(buffer, ".type;\n");

				return type;
			}
			else
			{
				SnekAssert(false);
				return {};
			}
		}
		else if (operandType->typeKind == TYPE_TYPE)
		{
			SnekAssert(member->operand->type == NODE_IDENTIFIER);

			Identifier* typeName = (Identifier*)member->operand;
			Symbol* symbol = getIdentifierSymbol(codegen->globalScope, typeName);
			SnekAssert(symbol);

			if (symbol->declaration->type == NODE_ENUM)
			{
				Enum* enum_ = &symbol->declaration->enum_;

				EnumValue* enumValue = enum_->values[member->index];

				Value value = {};
				value.type = member->inferredType;
				snprintf(value.name, sizeof(value.name), "%lld", enumValue->intValue);

				return value;
			}
			else
			{
				SnekAssert(false);
				return {};
			}
		}
		else
		{
			SnekAssert(false);
			return {};
		}
	}
	else if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		CompoundExpression* compound = (CompoundExpression*)expression;
		return emitExpression(codegen, compound->value, buffer);
	}
	else if (expression->type == NODE_EXPRESSION_LIST)
	{
		ExpressionList* expressionList = (ExpressionList*)expression;

		int mark = codegen->scratch.mark();
		for (int i = 0; i < expressionList->numValues; i++)
		{
			Value value = emitExpression(codegen, expressionList->values[i], buffer);
			codegen->scratch.add(value);
		}

		Value* values = codegen->scratch.getData<Value>(mark);

		declareType(codegen, expressionList->inferredType);

		Value tuple = declareLocalValue(codegen, expressionList->inferredType, buffer);
		emitChar(buffer, '{');

		for (int i = 0; i < expressionList->numValues; i++)
		{
			Value value = values[i];
			emitValue(buffer, value);
			if (i < expressionList->numValues - 1)
				emitChar(buffer, ',');
		}

		emitString(buffer, "};\n");

		codegen->scratch.release(mark);

		return tuple;
	}
	else if (expression->type == NODE_ARRAY_INITIALIZER)
	{
		ArrayInitializer* arrayInitializer = (ArrayInitializer*)expression;

		SnekAssert(arrayInitializer->inferredType->typeKind == TYPE_ARRAY);

		int mark = codegen->scratch.mark();
		for (int i = 0; i < arrayInitializer->numValues; i++)
		{
			Value value = emitExpression(codegen, arrayInitializer->values[i], buffer);
			codegen->scratch.add(value);
		}

		Value* values = codegen->scratch.getData<Value>(mark);
		int numValues = codegen->scratch.count<Value>(mark);

		declareType(codegen, arrayInitializer->inferredType);

		Value data = createLocalValue(codegen, arrayInitializer->inferredType->array.elementType);

		emitIndentation(codegen, buffer);
		emitType(codegen, arrayInitializer->inferredType->array.elementType, buffer);
		emitChar(buffer, ' ');
		emitValue(buffer, data);
		emitString(buffer, "[]=");
		emitChar(buffer, '{');

		for (int i = 0; i < arrayInitializer->numValues; i++)
		{
			Value value = values[i];
			emitValue(buffer, value);
			if (i < arrayInitializer->numValues - 1)
				emitChar(buffer, ',');
		}

		emitString(buffer, "};\n");

		codegen->scratch.release(mark);

		Value value = getExpressionValue(codegen, buffer, arrayInitializer->inferredType, "(#t){#v,#i}", arrayInitializer->inferredType, data, numValues);
		return value;
	}
	else if (expression->type == NODE_BINARY_OPERATOR)
	{
		BinaryOperator* binaryOperator = (BinaryOperator*)expression;

		Value left = emitExpression(codegen, binaryOperator->left, buffer);
		Value right = emitExpression(codegen, binaryOperator->right, buffer);

		Value value = getExpressionValue(codegen, buffer, binaryOperator->inferredType, "(#v#o#v)", left, binaryOperator->op, right);
		return value;

		Value result = declareLocalValue(codegen, binaryOperator->inferredType, buffer);

		emitValue(buffer, left);
		emitOperator(buffer, binaryOperator->op);
		emitValue(buffer, right);
		emitString(buffer, ";\n");

		return result;
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = (UnaryOperator*)expression;

		Value operand = emitExpression(codegen, unaryOperator->operand, buffer);

		if (unaryOperator->op == OPERATOR_INCREMENT_POSTFIX)
		{
			SnekAssert(operand.lvalue);

			//Value value = getExpressionValue(codegen, buffer, unaryOperator->inferredType, "#v++", operand);
			//return value;

			Value oldValue = declareLocalValue(codegen, unaryOperator->inferredType, buffer);
			emitValue(buffer, operand);
			emitString(buffer, ";\n");

			newLine(codegen, buffer);
			emitValue(buffer, operand);
			emitChar(buffer, '=');
			emitValue(buffer, oldValue);
			emitString(buffer, "+1;\n");

			return oldValue;
		}
		else if (unaryOperator->op == OPERATOR_DECREMENT_POSTFIX)
		{
			SnekAssert(operand.lvalue);

			//Value value = getExpressionValue(codegen, buffer, unaryOperator->inferredType, "#v--", operand);
			//return value;

			Value oldValue = declareLocalValue(codegen, unaryOperator->inferredType, buffer);
			emitValue(buffer, operand);
			emitString(buffer, ";\n");

			newLine(codegen, buffer);
			emitValue(buffer, operand);
			emitChar(buffer, '=');
			emitValue(buffer, oldValue);
			emitString(buffer, "-1;\n");

			return oldValue;
		}
		else if (unaryOperator->op == OPERATOR_INCREMENT_PREFIX)
		{
			SnekAssert(operand.lvalue);

			//Value value = getExpressionValue(codegen, buffer, unaryOperator->inferredType, "(++#v)", operand);
			//return value;

			newLine(codegen, buffer);
			emitValue(buffer, operand);
			emitChar(buffer, '=');
			emitValue(buffer, operand);
			emitString(buffer, "+1;\n");

			return operand;
		}
		else if (unaryOperator->op == OPERATOR_DECREMENT_PREFIX)
		{
			SnekAssert(operand.lvalue);

			//Value value = getExpressionValue(codegen, buffer, unaryOperator->inferredType, "(--#v)", operand);
			//return value;

			newLine(codegen, buffer);
			emitValue(buffer, operand);
			emitChar(buffer, '=');
			emitValue(buffer, operand);
			emitString(buffer, "-1;\n");

			return operand;
		}
		else if (unaryOperator->op == OPERATOR_PLUS_PREFIX)
		{
			return operand;
		}
		else if (unaryOperator->op == OPERATOR_MINUS_PREFIX)
		{
			Value value = getExpressionValue(codegen, buffer, unaryOperator->inferredType, "(-#v)", operand);
			return value;

			Value result = declareLocalValue(codegen, unaryOperator->inferredType, buffer);
			emitChar(buffer, '-');
			emitValue(buffer, operand);
			emitString(buffer, ";\n");

			return result;
		}
		else if (unaryOperator->op == OPERATOR_LOGICAL_NOT)
		{
			Value value = getExpressionValue(codegen, buffer, unaryOperator->inferredType, "(!#v)", operand);
			return value;

			Value result = declareLocalValue(codegen, unaryOperator->inferredType, buffer);
			emitChar(buffer, '!');
			emitValue(buffer, operand);
			emitString(buffer, ";\n");

			return result;
		}
		else if (unaryOperator->op == OPERATOR_BITWISE_NOT)
		{
			Value value = getExpressionValue(codegen, buffer, unaryOperator->inferredType, "(~#v)", operand);
			return value;

			Value result = declareLocalValue(codegen, unaryOperator->inferredType, buffer);
			emitChar(buffer, '~');
			emitValue(buffer, operand);
			emitString(buffer, ";\n");

			return result;
		}
		else if (unaryOperator->op == OPERATOR_DEREFERENCE)
		{
			// null check

			SourceLocation start, end;
			getSourceLocation(codegen->currentFile, (Node*)unaryOperator, &start, &end);

			newLine(codegen, buffer);
			emitString(buffer, "__null_check(");
			emitValue(buffer, operand);
			emitString(buffer, ",\"");
			emitString(buffer, codegen->currentFile->localPath);
			emitString(buffer, "\",");
			emitInteger(buffer, start.line + 1);
			emitString(buffer, ",");
			emitInteger(buffer, start.col + 1);
			emitString(buffer, ");\n");

			Value value = getExpressionValueLValue(codegen, buffer, unaryOperator->inferredType, "(*#v)", operand);
			return value;

			if (!operand.isIdentifier)
			{
				Value result = {};
				result.type = unaryOperator->inferredType;
				result.lvalue = true;
				snprintf(result.name, sizeof(result.name), "(*%s)", operand.name);

				return result;
			}
			else if (operand.identifier.length <= 28)
			{
				Value result = {};
				result.type = unaryOperator->inferredType;
				result.lvalue = true;
				snprintf(result.name, sizeof(result.name), "(*%.*s)", operand.identifier.length, operand.identifier.ptr);

				return result;
			}
			else
			{
				// make sure the name fits by copying it to a new variable

				Value result = declareLocalValue(codegen, getPointerType(codegen->types, unaryOperator->inferredType, codegen->currentFile), buffer);
				emitChar(buffer, '&');
				emitValue(buffer, operand);
				emitString(buffer, ";\n");

				Value deref = {};
				deref.type = unaryOperator->inferredType;
				deref.lvalue = true;
				snprintf(deref.name, sizeof(deref.name), "(*%s)", deref.name);

				return deref;
			}
		}
		else if (unaryOperator->op == OPERATOR_ADDRESS)
		{
			SnekAssert(operand.lvalue);

			Value value = getExpressionValue(codegen, buffer, unaryOperator->inferredType, "(&#v)", operand);
			return value;

			Value result = declareLocalValue(codegen, unaryOperator->inferredType, buffer);
			emitChar(buffer, '&');
			emitValue(buffer, operand);
			emitString(buffer, ";\n");

			return result;
		}
		else
		{
			SnekAssert(false);
			return {};
		}
	}
	else if (expression->type == NODE_FUNCTION_CALL)
	{
		FunctionCall* functionCall = (FunctionCall*)expression;

		Value operand = emitExpression(codegen, functionCall->expression, buffer);

		bool memberFunction = false;
		Value memberFunctionInstance = {};

		if (functionCall->expression->type == NODE_MEMBER_ACCESS)
		{
			MemberAccess* memberAccess = (MemberAccess*)functionCall->expression;
			if (!memberAccess->functionNameSpace)
			{
				memberFunction = true;
				memberFunctionInstance = memberAccess->memberFunctionInstance;
			}
		}
		else if (functionCall->expression->type == NODE_GENERIC_OPERATOR)
		{
			GenericOperator* genericOperator = (GenericOperator*)functionCall->expression;
			if (genericOperator->expression->type == NODE_MEMBER_ACCESS)
			{
				MemberAccess* memberAccess = (MemberAccess*)genericOperator->expression;
				if (!memberAccess->functionNameSpace)
				{
					memberFunction = true;
					memberFunctionInstance = memberAccess->memberFunctionInstance;
				}
			}
		}

		int mark = codegen->scratch.mark();
		for (int i = 0; i < functionCall->numArgs; i++)
		{
			Value arg = emitExpression(codegen, functionCall->args[i], buffer);
			codegen->scratch.add(arg);
		}

		Value* args = codegen->scratch.getData<Value>(mark);

		Type* functionType = functionCall->expression->inferredType;
		functionType = unwrapType(functionType);
		SnekAssert(functionType->typeKind == TYPE_FUNCTION);

		Value result = {};
		bool isVirtualCall = false;
		if (memberFunction && (memberFunctionInstance.type->typeKind == TYPE_STRUCT || memberFunctionInstance.type->typeKind == TYPE_POINTER && memberFunctionInstance.type->pointer.elementType->typeKind == TYPE_STRUCT))
		{
			Struct* struct_ = memberFunctionInstance.type->typeKind == TYPE_POINTER ? memberFunctionInstance.type->pointer.elementType->struct_.declaration : memberFunctionInstance.type->struct_.declaration;
			Symbol* functionSymbol = functionCall->expression->type == NODE_IDENTIFIER ? getIdentifierSymbol(codegen->globalScope, (Identifier*)functionCall->expression) :
				functionCall->expression->type == NODE_MEMBER_ACCESS ? getMemberAccessSymbol(codegen->globalScope, (MemberAccess*)functionCall->expression) : nullptr;
			if (functionSymbol && structHasVirtual(struct_, functionSymbol))
			{
				// virtual call

				if (functionType->function.returnType)
				{
					result = declareLocalValue(codegen, functionType->function.returnType, buffer);
					emitString(buffer, "{0};\n");
				}

				emitIndentation(codegen, buffer);
				emitString(buffer, "switch(");
				emitValue(buffer, memberFunctionInstance);
				if (memberFunctionInstance.type->typeKind == TYPE_POINTER)
					emitString(buffer, "->");
				else
					emitChar(buffer, '.');
				emitString(buffer, "__type){\n");

				virtualCall(codegen, struct_, functionSymbol, functionCall->numArgs, args, functionType->function.returnType, memberFunctionInstance, result, buffer);

				emitIndentation(codegen, buffer);
				emitString(buffer, "}\n");

				isVirtualCall = true;
			}
		}

		if (!isVirtualCall)
		{
			result = emitCall(codegen, operand, functionType, functionCall->numArgs, args, memberFunction, memberFunctionInstance, buffer);
		}

		codegen->scratch.release(mark);

		return result;
	}
	else if (expression->type == NODE_ARRAY_SUBSCRIPT)
	{
		ArraySubscript* subscript = (ArraySubscript*)expression;

		Value operand = emitExpression(codegen, subscript->operand, buffer);

		Value index = emitExpression(codegen, subscript->arg, buffer);

		SourceLocation start, end;
		getSourceLocation(codegen->currentFile, (Node*)subscript, &start, &end);

		if (operand.type->typeKind == TYPE_STRING)
		{
			// bounds check

			newLine(codegen, buffer);
			emitString(buffer, "__bounds_check(");
			emitValue(buffer, index);
			emitString(buffer, ">=0&&");
			emitValue(buffer, index);
			emitString(buffer, "<");
			emitValue(buffer, operand);
			emitString(buffer, ".length,\"");
			emitString(buffer, codegen->currentFile->localPath);
			emitString(buffer, "\",");
			emitInteger(buffer, start.line + 1);
			emitString(buffer, ",");
			emitInteger(buffer, start.col + 1);
			emitString(buffer, ");\n");

			Value value = getExpressionValueLValue(codegen, buffer, subscript->inferredType, "#v.data[#v]", operand, index);
			return value;

			Type* charPtrType = getPointerType(codegen->types, subscript->inferredType, codegen->currentFile);
			Value charPtr = declareLocalValue(codegen, charPtrType, buffer);
			emitChar(buffer, '&');
			emitValue(buffer, operand);
			emitString(buffer, ".data[");
			emitValue(buffer, index);
			emitString(buffer, "];\n");

			Value result = {};
			result.type = subscript->inferredType;
			result.lvalue = true;
			snprintf(result.name, sizeof(result.name), "(*%s)", charPtr.name);

			return result;
		}
		else if (operand.type->typeKind == TYPE_ARRAY)
		{
			// bounds check

			newLine(codegen, buffer);
			emitString(buffer, "__bounds_check(");
			emitValue(buffer, index);
			emitString(buffer, ">=0&&");
			emitValue(buffer, index);
			emitString(buffer, "<");
			if (operand.type->array.size == 0)
			{
				emitValue(buffer, operand);
				emitString(buffer, ".size");
			}
			else
			{
				emitInteger(buffer, operand.type->array.size);
			}
			emitString(buffer, ",\"");
			emitString(buffer, codegen->currentFile->localPath);
			emitString(buffer, "\",");
			emitInteger(buffer, start.line + 1);
			emitString(buffer, ",");
			emitInteger(buffer, start.col + 1);
			emitString(buffer, ");\n");

			Value value = getExpressionValueLValue(codegen, buffer, subscript->inferredType, "#v.data[#v]", operand, index);
			return value;

			Type* ptrType = getPointerType(codegen->types, subscript->inferredType, codegen->currentFile);
			Value ptr = declareLocalValue(codegen, ptrType, buffer);
			emitChar(buffer, '&');
			emitValue(buffer, operand);
			emitString(buffer, ".data[");
			emitValue(buffer, index);
			emitString(buffer, "];\n");

			Value result = {};
			result.type = subscript->inferredType;
			result.lvalue = true;
			snprintf(result.name, sizeof(result.name), "(*%s)", ptr.name);

			return result;
		}
		else if (operand.type->typeKind == TYPE_POINTER)
		{
			Value value = getExpressionValueLValue(codegen, buffer, subscript->inferredType, "#v[#v]", operand, index);
			return value;

			Type* ptrType = getPointerType(codegen->types, subscript->inferredType, codegen->currentFile);
			Value ptr = declareLocalValue(codegen, ptrType, buffer);
			emitChar(buffer, '&');
			emitValue(buffer, operand);
			emitChar(buffer, '[');
			emitValue(buffer, index);
			emitString(buffer, "];\n");

			Value result = {};
			result.type = subscript->inferredType;
			result.lvalue = true;
			snprintf(result.name, sizeof(result.name), "(*%s)", ptr.name);

			return result;
		}
		else
		{
			SnekAssert(false);
			return {};
		}
	}
	else if (expression->type == NODE_ARRAY_SLICE)
	{
		ArraySlice* slice = (ArraySlice*)expression;

		Value operand = emitExpression(codegen, slice->operand, buffer);

		Value low = {}, high = {};

		if (slice->low)
			low = emitExpression(codegen, slice->low, buffer);
		if (slice->high)
			high = emitExpression(codegen, slice->high, buffer);

		SourceLocation start, end;
		getSourceLocation(codegen->currentFile, (Node*)slice, &start, &end);

		if (operand.type->typeKind == TYPE_STRING)
		{
			if (!slice->low)
			{
				low.type = getUInt64Type(codegen->types);
				sprintf(low.name, "0");
			}
			if (!slice->high)
			{
				high = getExpressionValueLValue(codegen, buffer, getUInt64Type(codegen->types), "#v.size", operand);

				//high = declareLocalValue(codegen, getUInt64Type(codegen->types), buffer);
				//emitValue(buffer, operand);
				//emitString(buffer, ".length;\n");
			}

			// bounds check

			newLine(codegen, buffer);
			emitString(buffer, "__bounds_check(");
			emitValue(buffer, low);
			emitString(buffer, ">=0&&");
			emitValue(buffer, low);
			emitString(buffer, "<");
			emitValue(buffer, operand);
			emitString(buffer, ".length,\"");
			emitString(buffer, codegen->currentFile->localPath);
			emitString(buffer, "\",");
			emitInteger(buffer, start.line + 1);
			emitString(buffer, ",");
			emitInteger(buffer, start.col + 1);
			emitString(buffer, ");\n");

			newLine(codegen, buffer);
			emitString(buffer, "__bounds_check(");
			emitValue(buffer, high);
			emitString(buffer, ">=");
			emitValue(buffer, low);
			emitString(buffer, "&&");
			emitValue(buffer, high);
			emitString(buffer, "<=");
			emitValue(buffer, operand);
			emitString(buffer, ".length,\"");
			emitString(buffer, codegen->currentFile->localPath);
			emitString(buffer, "\",");
			emitInteger(buffer, start.line + 1);
			emitString(buffer, ",");
			emitInteger(buffer, start.col + 1);
			emitString(buffer, ");\n");

			Value value = getExpressionValue(codegen, buffer, slice->inferredType, "(#t){&#v.data[#v],#v-#v}", slice->inferredType, operand, low, high, low);
			return value;

			Value result = declareLocalValue(codegen, slice->inferredType, buffer);

			emitString(buffer, "{&");
			emitValue(buffer, operand);
			emitString(buffer, ".data[");
			emitValue(buffer, low);
			emitString(buffer, "],");
			emitValue(buffer, high);
			emitChar(buffer, '-');
			emitValue(buffer, low);
			emitString(buffer, ";}\n");

			return result;
		}
		else if (operand.type->typeKind == TYPE_ARRAY)
		{
			if (!slice->low)
			{
				low.type = getUInt64Type(codegen->types);
				sprintf(low.name, "0");
			}
			if (!slice->high)
			{
				high = getExpressionValueLValue(codegen, buffer, getUInt64Type(codegen->types), "#v.size", operand);

				//high = declareLocalValue(codegen, getUInt64Type(codegen->types), buffer);
				//emitValue(buffer, operand);
				//emitString(buffer, ".size;\n");
			}

			// bounds check

			newLine(codegen, buffer);
			emitString(buffer, "__bounds_check(");
			emitValue(buffer, low);
			emitString(buffer, ">=0&&");
			emitValue(buffer, low);
			emitString(buffer, "<");
			if (operand.type->array.size == 0)
			{
				emitValue(buffer, operand);
				emitString(buffer, ".size");
			}
			else
			{
				emitInteger(buffer, operand.type->array.size);
			}
			emitString(buffer, ",\"");
			emitString(buffer, codegen->currentFile->localPath);
			emitString(buffer, "\",");
			emitInteger(buffer, start.line + 1);
			emitString(buffer, ",");
			emitInteger(buffer, start.col + 1);
			emitString(buffer, ");\n");

			newLine(codegen, buffer);
			emitString(buffer, "__bounds_check(");
			emitValue(buffer, high);
			emitString(buffer, ">=");
			emitValue(buffer, low);
			emitString(buffer, "&&");
			emitValue(buffer, high);
			emitString(buffer, "<=");
			if (operand.type->array.size == 0)
			{
				emitValue(buffer, operand);
				emitString(buffer, ".size");
			}
			else
			{
				emitInteger(buffer, operand.type->array.size);
			}
			emitString(buffer, ",\"");
			emitString(buffer, codegen->currentFile->localPath);
			emitString(buffer, "\",");
			emitInteger(buffer, start.line + 1);
			emitString(buffer, ",");
			emitInteger(buffer, start.col + 1);
			emitString(buffer, ");\n");

			Value value = getExpressionValue(codegen, buffer, slice->inferredType, "(#t){&#v.data[#v],#v-#v}", slice->inferredType, operand, low, high, low);
			return value;

			Value result = declareLocalValue(codegen, slice->inferredType, buffer);

			emitString(buffer, "{&");
			emitValue(buffer, operand);
			emitString(buffer, ".data[");
			emitValue(buffer, low);
			emitString(buffer, "],");
			emitValue(buffer, high);
			emitChar(buffer, '-');
			emitValue(buffer, low);
			emitString(buffer, "};\n");

			return result;
		}
		else if (operand.type->typeKind == TYPE_POINTER)
		{
			if (!slice->low)
			{
				low.type = getUInt64Type(codegen->types);
				sprintf(low.name, "0");
			}
			SnekAssert(slice->high);

			Value value = getExpressionValue(codegen, buffer, slice->inferredType, "(#t){&#v[#v],#v-#v}", slice->inferredType, operand, low, high, low);
			return value;

			Value result = declareLocalValue(codegen, slice->inferredType, buffer);

			emitString(buffer, "{&");
			emitValue(buffer, operand);
			emitString(buffer, "[");
			emitValue(buffer, low);
			emitString(buffer, "],");
			emitValue(buffer, high);
			emitChar(buffer, '-');
			emitValue(buffer, low);
			emitString(buffer, "};\n");

			return result;
		}
		else
		{
			SnekAssert(false);
			return {};
		}
	}
	else if (expression->type == NODE_GENERIC_OPERATOR)
	{
		GenericOperator* genericOperator = (GenericOperator*)expression;

		return emitExpression(codegen, genericOperator->expression, buffer);
	}
	else if (expression->type == NODE_IMPLICIT_ENUM_MEMBER)
	{
		ImplicitEnumMember* member = (ImplicitEnumMember*)expression;

		SnekAssert(member->inferredType->typeKind == TYPE_ENUM && member->index != -1);
		Enum* enum_ = member->inferredType->enum_.declaration;
		EnumValue* enumValue = enum_->values[member->index];

		Value value = {};
		value.type = member->inferredType;
		snprintf(value.name, sizeof(value.name), "%lld", enumValue->intValue);

		return value;
	}
	else if (expression->type == NODE_TERNARY_CONDITION)
	{
		TernaryCondition* ternary = (TernaryCondition*)expression;

		Value condition = emitExpression(codegen, ternary->condition, buffer);
		Value then = emitExpression(codegen, ternary->then, buffer);
		Value else_ = emitExpression(codegen, ternary->else_, buffer);

		Value value = getExpressionValue(codegen, buffer, ternary->inferredType, "(#v?#v:#v)", condition, then, else_);
		return value;

		Value result = declareLocalValue(codegen, ternary->inferredType, buffer);
		emitValue(buffer, condition);
		emitChar(buffer, '?');
		emitValue(buffer, then);
		emitChar(buffer, ':');
		emitValue(buffer, else_);
		emitString(buffer, ";\n");

		return result;
	}
	else if (expression->type == NODE_CAST)
	{
		Cast* cast = (Cast*)expression;

		if (cast->targetType)
			declareType(codegen, cast->targetType->inferredType);

		Value expression = emitExpression(codegen, cast->expression, buffer);

		Type* expressionType = cast->expression->inferredType;
		Type* targetType = cast->inferredType;

		if (targetType->typeKind == TYPE_BOOL)
		{
			if (expressionType->typeKind == TYPE_STRING)
			{
				Value value = getExpressionValue(codegen, buffer, &codegen->types->primitiveTypes[TYPE_BOOL], "(#v).data", expression);
				return value;
			}
		}
		else if (targetType->typeKind == TYPE_STRING)
		{
			if (cast->expression2)
			{
				Value expression2 = emitExpression(codegen, cast->expression2, buffer);

				Value value = getExpressionValue(codegen, buffer, getStringType(codegen->types), "(string){#v,#v}", expression, expression2);
				return value;

				Value str = declareLocalValue(codegen, getStringType(codegen->types), buffer);

				emitChar(buffer, '{');
				emitValue(buffer, expression);
				emitChar(buffer, ',');
				emitValue(buffer, expression2);
				emitString(buffer, "};\n");

				return str;
			}
			else if (isCharPointerType(expressionType))
			{
				Value value = getExpressionValue(codegen, buffer, getStringType(codegen->types), "(string){#v,cstrl(#v)}", expression, expression);
				return value;

				Value str = declareLocalValue(codegen, getStringType(codegen->types), buffer);

				emitChar(buffer, '{');
				emitValue(buffer, expression);
				emitString(buffer, ",cstrl(");
				emitValue(buffer, expression);
				emitString(buffer, ")};\n");

				return str;
			}
		}
		else if (targetType->typeKind == TYPE_ARRAY)
		{
			if (expressionType->typeKind == TYPE_ARRAY)
			{
				if (expressionType->array.size != 0 && targetType->array.size == 0)
				{
					Value value = getExpressionValue(codegen, buffer, targetType, "(#t){#v.data,#l}", targetType, expression, expressionType->array.size);
					return value;

					Value result = declareLocalValue(codegen, targetType, buffer);

					emitChar(buffer, '{');
					emitValue(buffer, expression);
					emitString(buffer, ".data,");
					emitInteger(buffer, expressionType->array.size);
					emitString(buffer, "};\n");

					return result;
				}
			}
		}
		else if (targetType->typeKind == TYPE_REFERENCE)
		{
			SnekAssert(compareTypes(targetType->reference.elementType, expressionType));
			return getExpressionValue(codegen, buffer, targetType, "&#v", expression);
		}
		else if (targetType->typeKind == TYPE_ANY)
		{
			if (isIntegerType(expressionType))
			{
				Value value = getExpressionValue(codegen, buffer, targetType, "{.int_=(i64)#v,.type=#l}", expression, (int64_t)TYPE_INT_START);
				return value;

				Value result = declareLocalValue(codegen, targetType, buffer);

				emitString(buffer, "{.int_=");
				if (expressionType->typeKind != TYPE_INT64)
					emitString(buffer, "(i64)");
				emitValue(buffer, expression);
				emitString(buffer, ",.type=");
				emitInteger(buffer, (int64_t)TYPE_INT_START);
				emitString(buffer, "};\n");

				return result;
			}
			else if (isFloatingPointType(expressionType))
			{
				Value value = getExpressionValue(codegen, buffer, targetType, "{.float_=(double)#v,.type=#l}", expression, (int64_t)TYPE_FLOAT_START);
				return value;

				Value result = declareLocalValue(codegen, targetType, buffer);

				emitString(buffer, "{.float_=");
				if (expressionType->typeKind != TYPE_DOUBLE)
					emitString(buffer, "(double)");
				emitValue(buffer, expression);
				emitString(buffer, ",.type=");
				emitInteger(buffer, (int64_t)TYPE_FLOAT_START);
				emitString(buffer, "};\n");

				return result;
			}
			else if (expressionType->typeKind == TYPE_BOOL)
			{
				Value value = getExpressionValue(codegen, buffer, targetType, "{.bool_=#v,.type=#l}", expression, (int64_t)TYPE_BOOL);
				return value;

				Value result = declareLocalValue(codegen, targetType, buffer);

				emitString(buffer, "{.bool_=");
				emitValue(buffer, expression);
				emitString(buffer, ",.type=");
				emitInteger(buffer, (int64_t)TYPE_BOOL);
				emitString(buffer, "};\n");

				return result;
			}
			else
			{
				Value value = getExpressionValue(codegen, buffer, targetType, "{.ptr=(void*)&#v,.type=#l}", expression, (int64_t)expressionType->typeKind);
				return value;

				Value result = declareLocalValue(codegen, targetType, buffer);

				emitString(buffer, "{.ptr=&");
				emitValue(buffer, expression);
				emitString(buffer, ",.type=");
				emitInteger(buffer, (int)expressionType->typeKind);
				emitString(buffer, "};\n");

				return result;
			}
		}

		if (expressionType->typeKind == TYPE_ANY)
		{
			if (isIntegerType(targetType))
			{
				Value value = getExpressionValue(codegen, buffer, targetType, "(#t)#v.int_", targetType, expression);
				return value;

				Value result = declareLocalValue(codegen, targetType, buffer);

				if (targetType->typeKind != TYPE_INT64)
				{
					emitChar(buffer, '(');
					emitType(codegen, targetType, buffer);
					emitChar(buffer, ')');
				}
				emitValue(buffer, expression);
				emitString(buffer, ".int_;\n");

				return result;
			}
			else if (isFloatingPointType(targetType))
			{
				Value value = getExpressionValue(codegen, buffer, targetType, "(#t)#v.float_", targetType, expression);
				return value;

				Value result = declareLocalValue(codegen, targetType, buffer);

				if (targetType->typeKind != TYPE_DOUBLE)
				{
					emitChar(buffer, '(');
					emitType(codegen, targetType, buffer);
					emitChar(buffer, ')');
				}
				emitValue(buffer, expression);
				emitString(buffer, ".float_;\n");

				return result;
			}
			else if (targetType->typeKind == TYPE_BOOL)
			{
				Value value = getExpressionValue(codegen, buffer, targetType, "#v.bool_", expression);
				return value;

				Value result = declareLocalValue(codegen, targetType, buffer);
				emitValue(buffer, expression);
				emitString(buffer, ".bool_;\n");
				return result;
			}
			else if (targetType->typeKind == TYPE_ANY
				|| targetType->typeKind == TYPE_STRING
				|| targetType->typeKind == TYPE_STRUCT
				|| targetType->typeKind == TYPE_UNION
				|| targetType->typeKind == TYPE_ENUM
				|| targetType->typeKind == TYPE_ALIAS
				|| targetType->typeKind == TYPE_POINTER
				|| targetType->typeKind == TYPE_OPTIONAL
				|| targetType->typeKind == TYPE_FUNCTION
				|| targetType->typeKind == TYPE_ARRAY)
			{
				Value value = getExpressionValue(codegen, buffer, targetType, "*(#t*)#v.ptr", targetType, expression);
				return value;

				Value ptr = declareLocalValue(codegen, getPointerType(codegen->types, targetType, codegen->currentFile), buffer);

				emitChar(buffer, '(');
				emitType(codegen, targetType, buffer);
				emitString(buffer, "*)");
				emitValue(buffer, expression);
				emitString(buffer, ".ptr;\n");

				Value result = {};
				result.type = targetType;
				snprintf(result.name, sizeof(result.name), "(*%s)", ptr.name);

				return result;
			}
			else
			{
				SnekAssert(false);
			}
		}

		Value value = getExpressionValue(codegen, buffer, targetType, "(#t)#v", targetType, expression);
		return value;

		Value result = declareLocalValue(codegen, targetType, buffer);

		emitChar(buffer, '(');
		emitType(codegen, targetType, buffer);
		emitChar(buffer, ')');
		emitValue(buffer, expression);
		emitString(buffer, ";\n");

		return result;
	}

	SnekAssert(false);
	return {};
}

static void emitExpressionConstant(Codegen* codegen, Expression* expression, CodeBuffer* buffer)
{
	if (expression->type == NODE_INT_LITERAL ||
		expression->type == NODE_FLOAT_LITERAL ||
		//expression->type == NODE_STRING_LITERAL ||
		expression->type == NODE_CHAR_LITERAL ||
		expression->type == NODE_TRUE ||
		expression->type == NODE_FALSE ||
		expression->type == NODE_NULL_LITERAL)
	{
		Value value = emitExpression(codegen, expression, buffer);
		emitValue(buffer, value);
		return;
	}
	else if (expression->type == NODE_STRING_LITERAL)
	{
		StringLiteral* stringLiteral = (StringLiteral*)expression;

		if (expression->inferredType->typeKind == TYPE_STRING)
		{
			emitString(buffer, "{\"");
			emitString(buffer, stringLiteral->value);
			emitString(buffer, "\",");
			emitInteger(buffer, stringLiteral->value.length);
			emitString(buffer, "};\n");
			return;
		}
		else
		{
			emitChar(buffer, '"');
			emitString(buffer, stringLiteral->value);
			emitChar(buffer, '"');
		}
	}
	else if (expression->type == NODE_SIZEOF)
	{
		Sizeof* sizeof_ = (Sizeof*)expression;

		declareType(codegen, sizeof_->expressionType);

		emitString(buffer, "(u64)sizeof(");
		emitType(codegen, sizeof_->expressionType, buffer);
		emitString(buffer, ")");

		return;
	}
	else if (expression->type == NODE_IDENTIFIER)
	{
		Identifier* identifier = (Identifier*)expression;

		Symbol* symbol = getIdentifierSymbol(codegen->globalScope, identifier);
		if (symbol->type == SYMBOL_VARIABLE)
		{
			Node* declaration = symbol->declaration;
			if (declaration->type == NODE_GLOBAL_VARIABLE)
			{
				GlobalVariable* globalVariable = &declaration->globalVariable;
				bool isConstant = globalVariable->storage & STORAGE_CONSTANT;

				if (isConstant)
				{
					VariableDeclarator* declarator = getDeclarator(globalVariable, identifier->name);
					SnekAssert(declarator->value);

					return emitExpressionConstant(codegen, declarator->value, buffer);
				}
				else
				{
					SnekAssert(false);
				}
			}
			else if (declaration->type == NODE_VARIABLE_DECLARATION)
			{
				VariableDeclaration* variable = &declaration->variableDeclaration;
				bool isConstant = variable->storage & STORAGE_CONSTANT;

				if (isConstant)
				{
					VariableDeclarator* declarator = getDeclarator(variable, identifier->name);
					SnekAssert(declarator->value);

					return emitExpressionConstant(codegen, declarator->value, buffer);
				}
				else
				{
					SnekAssert(false);
				}
			}
		}
		else if (symbol->type == SYMBOL_TYPE)
		{
		}
		else if (symbol->type == SYMBOL_FUNCTION_SET)
		{
			SnekAssert(identifier->functionOverloadID != -1);
			Function* function = symbol->functionSet.overloads[identifier->functionOverloadID].declaration;

			if (symbol->file != codegen->currentFile->handle)
			{
				if (!codegen->declaredFunctions.contains(function))
				{
					declareFunction(codegen, function, &codegen->prototypesBuffer);
					codegen->declaredFunctions.add(function);
				}
			}

			return emitString(buffer, function->mangledName);
		}
		else if (symbol->type == SYMBOL_MACRO)
		{
		}

		emitString(buffer, identifier->name);
		return;
	}
	else if (expression->type == NODE_COMPOUND_EXPRESSION)
	{
		CompoundExpression* compound = (CompoundExpression*)expression;
		emitExpressionConstant(codegen, compound->value, buffer);
		return;
	}
	else if (expression->type == NODE_EXPRESSION_LIST)
	{
		ExpressionList* expressionList = (ExpressionList*)expression;

		declareType(codegen, expressionList->inferredType);

		emitChar(buffer, '(');
		emitType(codegen, expressionList->inferredType, buffer);
		emitString(buffer, "){");

		for (int i = 0; i < expressionList->numValues; i++)
		{
			emitExpressionConstant(codegen, expressionList->values[i], buffer);
			if (i < expressionList->numValues - 1)
				emitChar(buffer, ',');
		}

		emitChar(buffer, '}');
		return;
	}
	else if (expression->type == NODE_ARRAY_INITIALIZER)
	{
		ArrayInitializer* arrayInitializer = (ArrayInitializer*)expression;

		SnekAssert(arrayInitializer->inferredType->typeKind == TYPE_ARRAY);

		if (arrayInitializer->inferredType->array.size == 0)
		{
			declareType(codegen, arrayInitializer->inferredType);

			emitString(buffer, "{(const ");
			emitType(codegen, arrayInitializer->inferredType->array.elementType, buffer);
			emitString(buffer, "[]){");

			for (int i = 0; i < arrayInitializer->numValues; i++)
			{
				emitExpressionConstant(codegen, arrayInitializer->values[i], buffer);
				if (i < arrayInitializer->numValues - 1)
					emitChar(buffer, ',');
			}

			emitString(buffer, "}, ");
			emitInteger(buffer, arrayInitializer->numValues);
			emitChar(buffer, '}');
			return;
		}
		else
		{
			declareType(codegen, arrayInitializer->inferredType);

			emitChar(buffer, '(');
			emitType(codegen, arrayInitializer->inferredType, buffer);
			emitString(buffer, "){");

			for (int i = 0; i < arrayInitializer->numValues; i++)
			{
				emitExpressionConstant(codegen, arrayInitializer->values[i], buffer);
				if (i < arrayInitializer->numValues - 1)
					emitChar(buffer, ',');
			}

			emitChar(buffer, '}');
			return;
		}
	}
	else if (expression->type == NODE_BINARY_OPERATOR)
	{
		BinaryOperator* binaryOperator = (BinaryOperator*)expression;

		emitChar(buffer, '(');
		emitExpressionConstant(codegen, binaryOperator->left, buffer);
		emitOperator(buffer, binaryOperator->op);
		emitExpressionConstant(codegen, binaryOperator->right, buffer);
		emitChar(buffer, ')');
		return;
	}
	else if (expression->type == NODE_UNARY_OPERATOR)
	{
		UnaryOperator* unaryOperator = (UnaryOperator*)expression;

		if (unaryOperator->op == OPERATOR_PLUS_PREFIX)
		{
			emitExpressionConstant(codegen, unaryOperator->operand, buffer);
			return;
		}
		else if (unaryOperator->op == OPERATOR_MINUS_PREFIX)
		{
			emitChar(buffer, '-');
			emitExpressionConstant(codegen, unaryOperator->operand, buffer);
			return;
		}
		else if (unaryOperator->op == OPERATOR_LOGICAL_NOT)
		{
			emitChar(buffer, '!');
			emitExpressionConstant(codegen, unaryOperator->operand, buffer);
			return;
		}
		else if (unaryOperator->op == OPERATOR_BITWISE_NOT)
		{
			emitChar(buffer, '~');
			emitExpressionConstant(codegen, unaryOperator->operand, buffer);
			return;
		}
		else
		{
			SnekAssert(false);
		}
	}
	else if (expression->type == NODE_MEMBER_ACCESS)
	{
		MemberAccess* member = (MemberAccess*)expression;

		Type* operandType = member->operand->inferredType;

		if (operandType->typeKind == TYPE_TYPE)
		{
			SnekAssert(member->operand->type == NODE_IDENTIFIER);

			Identifier* typeName = (Identifier*)member->operand;
			Symbol* symbol = getIdentifierSymbol(codegen->globalScope, typeName);
			SnekAssert(symbol);

			if (symbol->declaration->type == NODE_ENUM)
			{
				Enum* enum_ = &symbol->declaration->enum_;

				EnumValue* enumValue = enum_->values[member->index];

				emitInteger(buffer, enumValue->intValue);
				return;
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
	else if (expression->type == NODE_TERNARY_CONDITION)
	{
		TernaryCondition* ternary = (TernaryCondition*)expression;

		int64_t conditionValue;
		if (constantFold(codegen->globalScope, ternary->condition, &conditionValue))
		{
			if (conditionValue)
				emitExpressionConstant(codegen, ternary->then, buffer);
			else
				emitExpressionConstant(codegen, ternary->else_, buffer);
			return;
		}
		else
		{
			SnekAssert(false);
		}
	}
	else if (expression->type == NODE_CAST)
	{
		Cast* cast = (Cast*)expression;

		if (cast->targetType)
			declareType(codegen, cast->targetType->inferredType);

		Type* expressionType = cast->expression->inferredType;
		Type* targetType = cast->inferredType;

		if (targetType->typeKind == TYPE_STRING)
		{
			if (cast->expression2)
			{
				emitChar(buffer, '{');
				emitExpressionConstant(codegen, cast->expression, buffer);
				emitChar(buffer, ',');
				emitExpressionConstant(codegen, cast->expression2, buffer);
				emitChar(buffer, '}');
				return;
			}
			else if (isCharPointerType(expressionType))
			{
				emitChar(buffer, '{');
				emitExpressionConstant(codegen, cast->expression, buffer);
				emitChar(buffer, ',');
				if (cast->expression->type == NODE_STRING_LITERAL)
					emitInteger(buffer, ((StringLiteral*)cast->expression)->value.length);
				else
				{
					emitString(buffer, "cstrl(");
					emitExpressionConstant(codegen, cast->expression, buffer);
					emitChar(buffer, ')');
				}
				emitChar(buffer, '}');
				return;
			}
		}
		else if (targetType->typeKind == TYPE_ARRAY)
		{
			if (expressionType->typeKind == TYPE_ARRAY)
			{
				if (expressionType->array.size != 0 && targetType->array.size == 0)
				{
					emitChar(buffer, '{');
					emitExpressionConstant(codegen, cast->expression, buffer);
					emitString(buffer, ".data,");
					emitInteger(buffer, expressionType->array.size);
					emitChar(buffer, '}');
					return;
				}
			}
		}
	}

	SnekAssert(false);
}

static void emitStatement(Codegen* codegen, Statement* statement, CodeBuffer* buffer)
{
	codegen->currentLine = getSourceLocation(codegen->currentFile, statement->start).line;

	if (statement->type == NODE_BLOCK_STATEMENT)
	{
		BlockStatement* block = (BlockStatement*)statement;
		for (int i = 0; i < block->numStatements; i++)
		{
			emitStatement(codegen, block->statements[i], buffer);
		}
	}
	else if (statement->type == NODE_IF)
	{
		If* if_ = (If*)statement;
		Value condition = emitExpression(codegen, if_->condition, buffer);

		newLine(codegen, buffer);
		emitString(buffer, "if(");
		emitValue(buffer, condition);
		emitString(buffer, "){\n");

		codegen->indentation++;
		emitStatement(codegen, if_->then, buffer);
		codegen->indentation--;

		newLine(codegen, buffer);
		emitString(buffer, "}");

		if (if_->else_)
		{
			emitString(buffer, "else{\n");

			codegen->indentation++;
			emitStatement(codegen, if_->else_, buffer);
			codegen->indentation--;

			newLine(codegen, buffer);
			emitString(buffer, "}");
		}

		emitString(buffer, "\n");
	}
	else if (statement->type == NODE_WHILE)
	{
		While* while_ = (While*)statement;

		newLine(codegen, buffer);
		emitString(buffer, "while(1){\n");

		codegen->indentation++;

		Value condition = emitExpression(codegen, while_->condition, buffer);
		newLine(codegen, buffer);
		emitString(buffer, "if(!");
		emitValue(buffer, condition);
		emitString(buffer, ")break;\n");

		emitStatement(codegen, while_->then, buffer);

		codegen->indentation--;

		newLine(codegen, buffer);
		emitString(buffer, "}\n");
	}
	else if (statement->type == NODE_FOR)
	{
		For* for_ = (For*)statement;

		if ((!for_->startValue || isConstant(codegen->globalScope, for_->startValue)) && isConstant(codegen->globalScope, for_->compareValue))
		{
			int64_t startValue = 0, compareValue;
			if (for_->startValue)
				constantFold(codegen->globalScope, for_->startValue, &startValue);
			constantFold(codegen->globalScope, for_->compareValue, &compareValue);

			StringView iteratorName = for_->iteratorName.length ? for_->iteratorName : CreateString("__it");

			newLine(codegen, buffer);
			emitString(buffer, "for(int ");
			emitString(buffer, iteratorName);
			emitChar(buffer, '=');
			emitInteger(buffer, startValue);
			emitChar(buffer, ';');
			emitString(buffer, iteratorName);
			emitChar(buffer, compareValue > startValue ? '<' : '>');
			if (for_->equals)
				emitChar(buffer, '=');
			emitInteger(buffer, compareValue);
			emitChar(buffer, ';');
			emitString(buffer, iteratorName);
			emitString(buffer, compareValue > startValue ? "++" : "--");
		}
		else
		{
			Value startValue;
			if (for_->startValue)
				startValue = emitExpression(codegen, for_->startValue, buffer);
			else
			{
				startValue = {};
				strcat(startValue.name, "0");
			}

			Value compareValue = emitExpression(codegen, for_->compareValue, buffer);

			StringView iteratorName = for_->iteratorName.length ? for_->iteratorName : CreateString("__it");

			//Value sign = getExpressionValue(codegen, buffer, getInt32Type(codegen->types), "(#v>=#v?1:-1)", compareValue, startValue);

			Value sign = declareLocalValue(codegen, &codegen->types->primitiveTypes[TYPE_INT32], buffer);
			emitValue(buffer, compareValue);
			emitString(buffer, ">=");
			emitValue(buffer, startValue);
			emitString(buffer, "?1:-1;\n");

			newLine(codegen, buffer);
			emitString(buffer, "for(int ");
			emitString(buffer, iteratorName);
			emitChar(buffer, '=');
			emitValue(buffer, startValue);
			emitChar(buffer, ';');
			emitString(buffer, iteratorName);
			emitChar(buffer, '*');
			emitValue(buffer, sign);
			emitChar(buffer, '<');
			if (for_->equals)
				emitChar(buffer, '=');
			emitValue(buffer, compareValue);
			emitChar(buffer, '*');
			emitValue(buffer, sign);
			emitChar(buffer, ';');
			emitString(buffer, iteratorName);
			emitString(buffer, "+=");
			emitValue(buffer, sign);
		}

		emitString(buffer, "){\n");

		codegen->indentation++;
		emitStatement(codegen, for_->body, buffer);
		codegen->indentation--;

		newLine(codegen, buffer);
		emitString(buffer, "}\n");
	}
	else if (statement->type == NODE_RETURN)
	{
		Return* return_ = (Return*)statement;

		Value value = {};
		if (return_->value)
			value = emitExpression(codegen, return_->value, buffer);

		newLine(codegen, buffer);
		emitString(buffer, "return");

		if (return_->value)
		{
			emitChar(buffer, ' ');
			emitValue(buffer, value);
		}

		emitString(buffer, ";\n");
	}
	else if (statement->type == NODE_BREAK)
	{
		newLine(codegen, buffer);
		emitString(buffer, "break;\n");
	}
	else if (statement->type == NODE_CONTINUE)
	{
		newLine(codegen, buffer);
		emitString(buffer, "continue;\n");
	}
	else if (statement->type == NODE_DEFER)
	{
	}
	else if (statement->type == NODE_VARIABLE_DECLARATION)
	{
		VariableDeclaration* variable = (VariableDeclaration*)statement;

		declareType(codegen, variable->variableType->inferredType);

		for (int i = 0; i < variable->numDeclarators; i++)
		{
			VariableDeclarator* declarator = &variable->declarators[i];

			Value value = {};
			if (declarator->value)
				value = emitExpression(codegen, declarator->value, buffer);

			newLine(codegen, buffer);
			if (variable->storage & STORAGE_CONSTANT)
				emitString(buffer, "const ");
			emitType(codegen, variable->variableType->inferredType, buffer);
			emitChar(buffer, ' ');
			emitString(buffer, declarator->name);

			if (declarator->value)
			{
				emitChar(buffer, '=');
				emitValue(buffer, value);
				emitString(buffer, ";\n");
			}
			else
			{
				emitString(buffer, "={0};\n");

				if (variable->variableType->inferredType->typeKind == TYPE_STRUCT && structIsVirtual(variable->variableType->inferredType))
				{
					emitIndentation(codegen, buffer);
					emitString(buffer, declarator->name);
					emitString(buffer, ".__type=");
					uint32_t typeId = hash(variable->variableType->inferredType->mangledName);
					emitInteger(buffer, typeId);
					emitString(buffer, ";\n");
				}
			}
		}
	}
	else if (statement->type == NODE_ASSIGNMENT)
	{
		Assignment* assignment = (Assignment*)statement;

		Value expression = emitExpression(codegen, assignment->expression, buffer);
		Value value = emitExpression(codegen, assignment->value, buffer);

		newLine(codegen, buffer);
		if (assignment->expression->inferredType->typeKind == TYPE_REFERENCE && assignment->op != OPERATOR_REF_ASSIGN)
		{
			SnekAssert(compareTypes(expression.type->reference.elementType, value.type));
			SnekAssert(assignment->op == OPERATOR_ASSIGN);
			emitChar(buffer, '*');
		}
		emitValue(buffer, expression);
		emitOperator(buffer, assignment->op);
		emitValue(buffer, value);
		emitString(buffer, ";\n");
	}
	else if (statement->type == NODE_EXPRESSION_STATEMENT)
	{
		ExpressionStatement* expression = (ExpressionStatement*)statement;
		emitExpression(codegen, expression->expression, buffer);
	}
}

static void emitFunctionDeclaration(Codegen* codegen, Function* function, CodeBuffer* buffer)
{
	if (function->storage & STORAGE_DLLIMPORT)
		emitString(buffer, "DLLIMPORT extern ");
	else if (function->storage & STORAGE_DLLEXPORT)
		emitString(buffer, "DLLEXPORT extern ");
	else if (function->storage & STORAGE_EXTERN)
		emitString(buffer, "extern ");
	else if (function->storage & STORAGE_PRIVATE)
		emitString(buffer, "static ");

	if (function->functionType->function.returnType)
		declareType(codegen, function->functionType->function.returnType);

	for (int i = 0; i < function->functionType->function.numParams; i++)
	{
		declareType(codegen, function->functionType->function.paramTypes[i]);
	}

	emitType(codegen, function->functionType->function.returnType ? function->functionType->function.returnType : &codegen->types->primitiveTypes[TYPE_VOID], buffer);
	emitString(buffer, " ");
	emitString(buffer, function->mangledName);
	emitString(buffer, "(");
	for (int i = 0; i < function->functionType->function.numParams; i++)
	{
		emitType(codegen, function->functionType->function.paramTypes[i], buffer);
		if (function->params[i]->name.length)
		{
			emitString(buffer, " ");
			emitString(buffer, function->params[i]->name);
		}
		if (i < function->functionType->function.numParams - 1)
			emitString(buffer, ",");
	}
	emitString(buffer, ");\n");
}

static void emitFunction(Codegen* codegen, Function* function, CodeBuffer* buffer)
{
	codegen->nextLocalID = 1;

	if (function->storage & STORAGE_DLLIMPORT)
		emitString(buffer, "DLLIMPORT extern ");
	else if (function->storage & STORAGE_DLLEXPORT)
		emitString(buffer, "DLLEXPORT extern ");
	else if (function->storage & STORAGE_EXTERN)
		emitString(buffer, "extern ");
	else if (function->storage & STORAGE_PRIVATE)
		emitString(buffer, "static ");

	if (function->functionType->function.returnType)
		declareType(codegen, function->functionType->function.returnType);

	for (int i = 0; i < function->functionType->function.numParams; i++)
	{
		declareType(codegen, function->functionType->function.paramTypes[i]);
	}

	emitType(codegen, function->functionType->function.returnType ? function->functionType->function.returnType : &codegen->types->primitiveTypes[TYPE_VOID], buffer);

	emitString(buffer, " ");
	emitString(buffer, function->mangledName);
	emitString(buffer, "(");

	for (int i = 0; i < function->functionType->function.numParams; i++)
	{
		emitType(codegen, function->functionType->function.paramTypes[i], buffer);
		if (function->params[i]->name.length)
		{
			emitString(buffer, " ");
			emitString(buffer, function->params[i]->name);
		}
		if (i < function->functionType->function.numParams - 1)
			emitString(buffer, ",");
	}

	emitString(buffer, "){\n");

	if (function->value)
	{
		codegen->currentLine = getSourceLocation(codegen->currentFile, function->value->start).line;

		Value value = emitExpression(codegen, function->value, buffer);

		codegen->indentation++;
		newLine(codegen, buffer);
		emitString(buffer, "return ");
		emitValue(buffer, value);
		emitString(buffer, ";\n");
		codegen->indentation--;
	}
	else
	{
		codegen->indentation++;
		for (int i = 0; i < function->numStatements; i++)
		{
			emitStatement(codegen, function->statements[i], buffer);
		}

		codegen->indentation--;
	}

	emitString(buffer, "}\n");
}

static void emitGlobalVariable(Codegen* codegen, GlobalVariable* globalVariable)
{
	declareType(codegen, globalVariable->variableType->inferredType);

	for (int i = 0; i < globalVariable->numDeclarators; i++)
	{
		VariableDeclarator* declarator = &globalVariable->declarators[i];

		bool isConstant = globalVariable->storage & STORAGE_CONSTANT;

		if (!isConstant)
		{
			CodeBuffer* buffer = &codegen->globalsBuffer;

			emitType(codegen, globalVariable->variableType->inferredType, buffer);
			emitChar(buffer, ' ');
			emitString(buffer, declarator->name);

			if (declarator->value)
			{
				emitChar(buffer, '=');
				emitExpressionConstant(codegen, declarator->value, buffer);
			}

			emitString(buffer, ";\n");
		}
	}
}

static Function* getFunction(AST* ast, const char* name)
{
	for (int i = 0; i < ast->numFunctions; i++)
	{
		Function* function = ast->functions[i];
		if (compareString(function->name, name))
			return function;
	}
	return nullptr;
}

static void generateEntryPoint(Codegen* codegen, CodeBuffer* buffer, Function* mainFunction)
{
	emitString(buffer, "int _main(int argc,string*argv){\n");

	codegen->indentation++;

	if (mainFunction->numParams)
	{
		Type* paramsType = getArrayType(codegen->types, getStringType(codegen->types), 0, codegen->currentFile);
		emitIndentation(codegen, buffer);
		emitType(codegen, paramsType, buffer);
		emitString(buffer, " args={argv,argc};\n");
	}

	if (mainFunction->returnType)
	{
		emitIndentation(codegen, buffer);
		emitString(buffer, "int result=");
	}
	else
	{
		emitIndentation(codegen, buffer);
	}

	emitString(buffer, mainFunction->mangledName);

	if (mainFunction->numParams)
	{
		emitString(buffer, "(args);\n");
	}
	else
	{
		emitString(buffer, "();\n");
	}

	if (mainFunction->returnType)
	{
		emitIndentation(codegen, buffer);
		emitString(buffer, "return result;\n");
	}
	else
	{
		emitIndentation(codegen, buffer);
		emitString(buffer, "return 0;\n");
	}

	codegen->indentation--;

	emitString(buffer, "}");
}

static void generateDllLoadFunction(Codegen* codegen, CodeBuffer* buffer, Function* dllReloadFunction)
{
	emitString(buffer, "DLLEXPORT extern int _dll_load(struct Globals*globals){\n");

	codegen->indentation++;

	emitIndentation(codegen, buffer);
	emitString(buffer, "__globals=globals;\n");

	emitIndentation(codegen, buffer);
	emitString(buffer, "return ");
	emitString(buffer, dllReloadFunction->mangledName);
	emitString(buffer, "();\n");

	codegen->indentation--;

	emitString(buffer, "}");
}

static void generateDllReloadFunction(Codegen* codegen, CodeBuffer* buffer, Function* dllReloadFunction)
{
	emitString(buffer, "DLLEXPORT extern int _dll_reload(struct Globals*globals){\n");

	codegen->indentation++;

	emitIndentation(codegen, buffer);
	emitString(buffer, "__globals=globals;\n");

	emitIndentation(codegen, buffer);
	emitString(buffer, "return ");
	emitString(buffer, dllReloadFunction->mangledName);
	emitString(buffer, "();\n");

	codegen->indentation--;

	emitString(buffer, "}");
}

bool emitFile(Codegen* codegen, File* f, const char* localPath, const char* out, bool debugInfo, bool hotreload)
{
	//codegen->declaredTypes.clear();
	//codegen->declaredTypeStubs.clear();
	//codegen->declaredVariables.clear();
	//codegen->declaredFunctions.clear();

	codegen->currentFile = f;
	codegen->debugInfo = debugInfo;
	codegen->hotreload = hotreload;

	//codegen->nextGlobalID = 1;
	//codegen->nextLocalID = 1;

	AST* ast = &f->ast;

	//FILE* file = fopen(out, "wb");
	//if (!file)
	//{
	//	fprintf(stderr, "Can't write output file '%s'\n", out);
	//	return false;
	//}

	//resetCodeBuffer(&codegen->typesBuffer);
	//resetCodeBuffer(&codegen->prototypesBuffer);
	//resetCodeBuffer(&codegen->globalsBuffer);
	//resetCodeBuffer(&codegen->functionsBuffer);

	//char prologue[256];
	//prologue[0] = 0;
	//
	//strcat(prologue, "// ");
	//strcat(prologue, localPath);
	//strcat(prologue, "\n#include <platform.h>\n");
	//
	//fwrite(prologue, 1, strlen(prologue), file);

	for (int i = 0; i < ast->numDeclarations; i++)
	{
		Node* declaration = ast->declarations[i];
		if (declaration->type == NODE_STRUCT)
		{
			if (!declaration->struct_.isGeneric)
				declareNamedStructStub(codegen, declaration->struct_.structType);
		}
		else if (declaration->type == NODE_UNION)
		{
			declareNamedUnionStub(codegen, declaration->union_.unionType);
		}
	}

	emitString(&codegen->functionsBuffer, "// ");
	emitString(&codegen->functionsBuffer, localPath);
	emitString(&codegen->functionsBuffer, "\n");

	for (int i = 0; i < ast->numDeclarations; i++)
	{
		Node* declaration = ast->declarations[i];
		if (declaration->type == NODE_STRUCT)
		{
			if (!declaration->struct_.isGeneric)
				declareNamedStruct(codegen, declaration->struct_.structType);
		}
		else if (declaration->type == NODE_UNION)
		{
			declareNamedUnion(codegen, declaration->union_.unionType);
		}
		else if (declaration->type == NODE_ENUM)
		{
			declareEnum(codegen, &declaration->enum_);
		}
		else if (declaration->type == NODE_TYPEDEF)
		{
			declareTypedef(codegen, &declaration->typedef_);
		}
		else if (declaration->type == NODE_FUNCTION)
		{
			if (!declaration->function.isGeneric)
			{
				emitFunctionDeclaration(codegen, &declaration->function, &codegen->prototypesBuffer);
				if (declaration->function.hasBody)
					emitFunction(codegen, &declaration->function, &codegen->functionsBuffer);
			}
			else
			{
				for (int j = 0; j < declaration->function.genericInstances.capacity; j++)
				{
					if (declaration->function.genericInstances.entries[j].key)
					{
						Function* genericInstance = declaration->function.genericInstances.entries[j].value;
						emitFunction(codegen, genericInstance, &codegen->functionsBuffer);
					}
				}
			}
		}
		else if (declaration->type == NODE_GLOBAL_VARIABLE)
		{
			emitGlobalVariable(codegen, &declaration->globalVariable);
		}
	}

	if (Function* mainFunction = getFunction(ast, "main"))
		generateEntryPoint(codegen, &codegen->functionsBuffer, mainFunction);
	if (Function* dllLoadFunction = getFunction(ast, "dll_load"))
		generateDllLoadFunction(codegen, &codegen->functionsBuffer, dllLoadFunction);
	if (Function* dllReloadFunction = getFunction(ast, "dll_reload"))
		generateDllReloadFunction(codegen, &codegen->functionsBuffer, dllReloadFunction);

	SnekAssert(codegen->indentation == 0);

	return true;
}

bool prepare(Codegen* codegen)
{
	codegen->outFile = fopen(codegen->outPath, "wb");
	if (!codegen->outFile)
	{
		fprintf(stderr, "Can't write output file '%s'\n", codegen->outPath);
		return false;
	}

	char prologue[256];
	prologue[0] = 0;

	strcat(prologue, "#include <platform.h>\n");

	fwrite(prologue, 1, strlen(prologue), codegen->outFile);

	return true;
}

void output(Codegen* codegen)
{
	if (codegen->typesBuffer.count)
	{
		fwrite("\n\n", 1, 2, codegen->outFile);
		fwrite(codegen->typesBuffer.data, 1, codegen->typesBuffer.count, codegen->outFile);
	}
	if (codegen->prototypesBuffer.count)
	{
		fwrite("\n\n", 1, 2, codegen->outFile);
		fwrite(codegen->prototypesBuffer.data, 1, codegen->prototypesBuffer.count, codegen->outFile);
	}
	if (codegen->constantBuffer.count)
	{
		fwrite("\n\n", 1, 2, codegen->outFile);
		fwrite(codegen->constantBuffer.data, 1, codegen->constantBuffer.count, codegen->outFile);
	}
	if (codegen->globalsBuffer.count)
	{
		fwrite("\n\n", 1, 2, codegen->outFile);
		fwrite("struct Globals{\n", 1, 16, codegen->outFile);
		fwrite(codegen->globalsBuffer.data, 1, codegen->globalsBuffer.count, codegen->outFile);
		fwrite("};\n", 1, 3, codegen->outFile);

		if (codegen->hotreload)
		{
			fwrite("struct Globals* __globals;\n", 1, 27, codegen->outFile);
		}
		else
		{
			fwrite("struct Globals __globals_data;\n", 1, 26, codegen->outFile);
			fwrite("struct Globals* __globals = &__globals_data;\n", 1, 45, codegen->outFile);
		}
	}
	if (codegen->functionsBuffer.count)
	{
		fwrite("\n\n", 1, 2, codegen->outFile);
		fwrite(codegen->functionsBuffer.data, 1, codegen->functionsBuffer.count, codegen->outFile);
	}

	fclose(codegen->outFile);

	//
	// [X] wrappers for dll_load and dll_reload
	// [X] allocate globals in launcher
	// [X] set __globals pointer on reload
	// [ ] initialize globals to default values
	//
}
