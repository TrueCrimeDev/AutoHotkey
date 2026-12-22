#include "stdafx.h"
#include "defines.h"
#include "globaldata.h"
#include "script.h"
#include "script_object.h"
#include "script_func_impl.h"
#include "abi.h"
#include "json.h"
#include "json_internal.h"

// ============================================================================
// Native JSON: scanner, parser, writer, the ordered JsonObject container, and
// the script-visible JSON class. See json.h for the API contract.
//
// Both parser and writer are recursive with an explicit depth cap (default 256,
// hard-clamped to JSON_MAX_DEPTH) that raises a catchable error well before the
// native stack is at risk. Script-level libraries die here by native stack
// overflow, which AHK reports as an UNCATCHABLE critical error that takes the
// host script down with it; a cap turns that into an ordinary throw.
// ============================================================================

using namespace ahk_json_internal;

namespace {

// ---------------------------------------------------------------------------
// Options
// ---------------------------------------------------------------------------

enum JsonBoolMode { JBOOL_INTEGER, JBOOL_NATIVE };
enum JsonNullMode { JNULL_EMPTY, JNULL_NATIVE };
enum JsonContainer { JCON_JSONOBJECT, JCON_MAP };

struct JsonParseOpts
{
	JsonContainer container = JCON_JSONOBJECT;
	JsonBoolMode booleans = JBOOL_INTEGER;
	JsonNullMode nulls = JNULL_EMPTY;
	int maxDepth = JSON_DEFAULT_DEPTH;
	bool allowComments = false;
	bool allowTrailingCommas = false;
	bool allowTopLevelScalar = true;
	bool strictNumberRange = false;
};



// ---------------------------------------------------------------------------
// Singletons: JSON.True / JSON.False / JSON.Null.
//
// These are plain objects, so they are truthy like every other object — AHK has
// no way to make a value both falsy and identifiable (TokenToBOOL, script2.cpp:
// 3502, treats every SYM_OBJECT as true). That is exactly why the default parse
// modes hand back 1/0/"" and keep provenance in the container's tag instead.
// ---------------------------------------------------------------------------

Object *g_JsonTrue, *g_JsonFalse, *g_JsonNull;

JsonTag TagOfSingleton(IObject *obj)
{
	if (obj == g_JsonTrue)  return JTAG_TRUE;
	if (obj == g_JsonFalse) return JTAG_FALSE;
	if (obj == g_JsonNull)  return JTAG_NULL;
	return JTAG_NONE;
}

// ---------------------------------------------------------------------------
// Scanner
// ---------------------------------------------------------------------------

struct JsonScanner
{
	LPCTSTR s;
	size_t n, i = 0;
	int line = 1;
	size_t lineStart = 0;
	const JsonParseOpts &opt;
	// Containers copy each string value before parsing the next one. Keys
	// need separate storage because they outlive the parse of their value.
	JsonBuf valueString;

	// Set when a parse fails; the caller turns these into the thrown error.
	bool failed = false;
	TCHAR errMsg[256] = { 0 };
	LPCTSTR errCode = _T("");
	size_t errPos = 0;
	bool rejectedTopNumber = false;
	int errLine = 1, errCol = 1;
	// Where the top-level value starts (after leading whitespace), for errors
	// about the value as a whole such as a rejected top-level scalar.
	size_t topPos = 0;
	int topLine = 1, topCol = 1;

	JsonScanner(LPCTSTR aText, size_t aLen, const JsonParseOpts &aOpt)
		: s(aText), n(aLen), opt(aOpt) {}

	int Col() const { return (int)(i - lineStart) + 1; }

	bool Fail(LPCTSTR aCode, LPCTSTR aMsg)
	{
		if (!failed)
		{
			failed = true;
			errCode = aCode;
			errPos = i;
			errLine = line;
			errCol = Col();
			sntprintf(errMsg, _countof(errMsg), _T("%s"), aMsg);
		}
		return false;
	}
	bool FailChar(LPCTSTR aCode, LPCTSTR aWhat)
	{
		TCHAR buf[160];
		if (i < n)
			sntprintf(buf, _countof(buf), _T("%s but found '%c'"), aWhat, s[i]);
		else
		{
			// Running out of input is its own condition, whatever was expected.
			sntprintf(buf, _countof(buf), _T("%s but reached the end of the text"), aWhat);
			aCode = _T("UnexpectedEnd");
		}
		return Fail(aCode, buf);
	}

	void Newline() { ++line; lineStart = i + 1; }

	void MarkTop() { topPos = i; topLine = line; topCol = Col(); }
	bool FailAtTop(LPCTSTR aCode, LPCTSTR aMsg)
	{
		if (!failed)
		{
			Fail(aCode, aMsg);
			errPos = topPos;
			errLine = topLine;
			errCol = topCol;
		}
		return false;
	}

	void SkipWs()
	{
		for (;;)
		{
			while (i < n)
			{
				TCHAR c = s[i];
				if (c == '\n') { Newline(); ++i; }
				else if (c == ' ' || c == '\t' || c == '\r') ++i;
				else break;
			}
			if (!opt.allowComments || i + 1 >= n || s[i] != '/')
				return;
			if (s[i + 1] == '/')
			{
				i += 2;
				while (i < n && s[i] != '\n')
					++i;
			}
			else if (s[i + 1] == '*')
			{
				i += 2;
				while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/'))
				{
					if (s[i] == '\n') Newline();
					++i;
				}
				if (i + 1 >= n)
				{
					Fail(_T("UnexpectedEnd"), _T("Unterminated /* comment"));
					return;
				}
				i += 2;
			}
			else
				return;
		}
	}

	// Decodes a JSON string literal. Assumes s[i] == '"'. aOut may be null to
	// validate the string (escapes, control chars) while allocating nothing —
	// so JSON.Validate reuses this exact grammar rather than a second copy.
	bool ReadString(JsonBuf *aOut, bool aIsKey = false)
	{
		++i; // opening quote
		size_t runStart = i;
		for (;;)
		{
			if (i >= n)
				return Fail(_T("UnexpectedEnd"), _T("Unterminated string"));
			TCHAR c = s[i];
			if (c == '"')
			{
				if (aOut) aOut->Put(s + runStart, i - runStart); // one copy of the unescaped run
				++i;
				return true;
			}
			if (c == '\\')
			{
				if (aOut) aOut->Put(s + runStart, i - runStart);
				++i;
				if (i >= n)
					return Fail(_T("UnexpectedEnd"), _T("Unterminated escape sequence"));
				TCHAR e = s[i];
				switch (e)
				{
				case '"':  if (aOut) aOut->Put('"');  break;
				case '\\': if (aOut) aOut->Put('\\'); break;
				case '/':  if (aOut) aOut->Put('/');  break;
				case 'b':  if (aOut) aOut->Put((TCHAR)8);  break;
				case 'f':  if (aOut) aOut->Put((TCHAR)12); break;
				case 'n':  if (aOut) aOut->Put('\n'); break;
				case 'r':  if (aOut) aOut->Put('\r'); break;
				case 't':  if (aOut) aOut->Put('\t'); break;
				case 'u':
				{
					if (i + 4 >= n)
						return Fail(_T("BadEscape"), _T("Truncated \\u escape sequence"));
					unsigned v = 0;
					for (int k = 1; k <= 4; ++k)
					{
						TCHAR h = s[i + k];
						unsigned d;
						if (h >= '0' && h <= '9') d = h - '0';
						else if (h >= 'a' && h <= 'f') d = 10 + h - 'a';
						else if (h >= 'A' && h <= 'F') d = 10 + h - 'A';
						else return Fail(_T("BadEscape"), _T("Invalid hex digit in \\u escape sequence"));
						v = v * 16 + d;
					}
					i += 4;
					// Object/Map keys are NUL-terminated engine strings. Reject a
					// key we cannot represent rather than silently merging it with
					// another key. String values still retain embedded U+0000.
					if (aIsKey && v == 0)
						return Fail(_T("UnsupportedKey"), _T("Object keys containing U+0000 are not supported"));
					// AHK strings are UTF-16, so a surrogate pair written as two
					// \u escapes lands as two correct code units with no work.
					if (aOut) aOut->Put((TCHAR)v);
					break;
				}
				default:
				{
					TCHAR buf[64];
					sntprintf(buf, _countof(buf), _T("Invalid escape sequence '\\%c'"), e);
					return Fail(_T("BadEscape"), buf);
				}
				}
				++i;
				runStart = i;
				continue;
			}
			if ((unsigned)c < 0x20)
				return Fail(_T("UnexpectedChar"), _T("Unescaped control character in string"));
			if (c == '\n')
				Newline();
			++i;
		}
	}
};

struct JsonKey
{
	TCHAR number[MAX_NUMBER_SIZE];
	LPCTSTR text;

	FResult Read(ExprTokenType &aKey)
	{
		if (TokenToObject(aKey))
			return FParamError(0, &aKey, _T("String"));
		size_t length;
		text = TokenToString(aKey, number, &length);
		if (wmemchr(text, L'\0', length))
			return FError(_T("Object keys containing U+0000 are not supported [UnsupportedKey]"), nullptr, ErrorPrototype::Json);
		return OK;
	}
};

} // anonymous namespace

bool ahk_json_internal::ReadJsonString(LPCTSTR aText, size_t aLength, JsonBuf &aOut)
{
	if (!aText || !aLength || *aText != '"' || aOut.failed)
		return false;
	JsonParseOpts options;
	JsonScanner scanner(aText, aLength, options);
	return scanner.ReadString(&aOut) && !aOut.failed;
}

// ============================================================================
// JsonObject — ordered, case-sensitive container
// ============================================================================

Object *JsonObject::sPrototype;
Object *JsonArray::sPrototype;

JsonArray *JsonArray::Create()
{
	auto arr = new JsonArray();
	arr->SetBase(sPrototype);
	return arr;
}

bool JsonArray::EnsureTagCapacity(index_t aRequired)
{
	if (mTagCap >= aRequired)
		return true;
	index_t cap = mTagCap ? (mTagCap <= MaxIndex / 2 ? mTagCap * 2 : MaxIndex) : 16;
	if (cap < aRequired)
		cap = aRequired;
	auto bigger = (JsonTag *)realloc(mTags, cap * sizeof(JsonTag));
	if (!bigger)
		return false;
	mTags = bigger;
	mTagCap = cap;
	return true;
}

bool JsonArray::AppendTagged(ExprTokenType &aValue, JsonTag aTag)
{
	if (!Append(aValue))
		return false;
	index_t len = Length();
	if (aTag != JTAG_NONE || mTags)
	{
		// OnInsert already expanded existing tags. Allocate lazily when the
		// first keyword arrives, initializing earlier numeric/string items.
		if (!mTags)
		{
			if (!EnsureTagCapacity(len))
				return false; // The parser releases the unfinished array.
			if (len > 1)
				memset(mTags, JTAG_NONE, (len - 1) * sizeof(JsonTag));
			mFlags |= ArrayHasHooks;
		}
		mTags[len - 1] = aTag;
		mTagCount = len;
	}
	return true;
}

ResultType JsonArray::OnInsert(index_t aIndex, index_t aCount)
{
	if (!mTags || !aCount)
		return OK;
	index_t len = Length();
	if (!EnsureTagCapacity(len + aCount))
		return FAIL;
	if (aIndex < len)
		memmove(mTags + aIndex + aCount, mTags + aIndex, (len - aIndex) * sizeof(JsonTag));
	if (aCount == 1)
		mTags[aIndex] = JTAG_NONE;
	else
		memset(mTags + aIndex, JTAG_NONE, aCount * sizeof(JsonTag));
	mTagCount = len + aCount;
	return OK;
}

void JsonArray::OnRemove(index_t aIndex, index_t aCount)
{
	if (!mTags || !aCount)
		return;
	index_t len = Length();
	if (aIndex + aCount < len)
		memmove(mTags + aIndex, mTags + aIndex + aCount, (len - aIndex - aCount) * sizeof(JsonTag));
	mTagCount = len - aCount;
}

void JsonArray::OnSet(index_t aIndex)
{
	if (mTags && aIndex < mTagCount)
		mTags[aIndex] = JTAG_NONE;
}

Array *JsonArray::Clone()
{
	auto arr = new JsonArray();
	if (!CloneArrayTo(*arr))
		return nullptr; // CloneArrayTo released arr.
	if (mTags && mTagCount)
	{
		arr->mTags = (JsonTag *)malloc(mTagCount * sizeof(JsonTag));
		if (!arr->mTags)
		{
			arr->Release();
			return nullptr;
		}
		memcpy(arr->mTags, mTags, mTagCount * sizeof(JsonTag));
		arr->mTagCount = mTagCount;
		arr->mTagCap = mTagCount;
		arr->mFlags |= ArrayHasHooks;
	}
	return arr;
}

JsonObject::~JsonObject()
{
	// Detach before releasing, as ClearItems() does: a __Delete callback reached
	// through a value must not find live slots on the container being destroyed.
	Slot *slots = mSlot;
	index_t count = mCount;
	mSlot = nullptr;
	mCount = mCapacity = 0;
	DropIndex();
	for (index_t k = 0; k < count; ++k)
	{
		free(slots[k].key);
		slots[k].value.Free();
	}
	free(slots);
}

JsonObject *JsonObject::Create()
{
	auto obj = new JsonObject();
	obj->SetBase(sPrototype);
	return obj;
}

// FNV-1a over the UTF-16 code units.
UINT32 JsonObject::HashKey(LPCTSTR aKey)
{
	UINT32 h = 2166136261u;
	for (; *aKey; ++aKey)
	{
		h ^= (UINT32)*aKey;
		h *= 16777619u;
	}
	return h;
}

// Below this many keys a linear scan of a compact array beats hashing.
#define JSON_INDEX_MIN 12

void JsonObject::DropIndex()
{
	free(mIndex);
	mIndex = nullptr;
	mIndexCap = 0;
}

void JsonObject::RebuildIndex()
{
	DropIndex();
	if (mCount < JSON_INDEX_MIN)
		return;
	index_t cap = 32;
	while (cap < mCount * 2)
		cap *= 2;
	mIndex = (UINT32 *)calloc(cap, sizeof(UINT32));
	if (!mIndex)
		return;   // stays correct without the index, just slower
	mIndexCap = cap;
	for (index_t k = 0; k < mCount; ++k)
	{
		index_t at = mSlot[k].hash & (cap - 1);
		while (mIndex[at])
			at = (at + 1) & (cap - 1);
		mIndex[at] = k + 1;
	}
}

JsonObject::Slot *JsonObject::Find(LPCTSTR aKey, UINT32 aHash) const
{
	if (mIndex)
	{
		index_t at = aHash & (mIndexCap - 1);
		while (UINT32 entry = mIndex[at])
		{
			Slot *slot = mSlot + (entry - 1);
			if (slot->hash == aHash && !_tcscmp(slot->key, aKey))
				return slot;
			at = (at + 1) & (mIndexCap - 1);
		}
		return nullptr;
	}
	for (index_t k = 0; k < mCount; ++k)
		if (mSlot[k].hash == aHash && !_tcscmp(mSlot[k].key, aKey))
			return mSlot + k;
	return nullptr;
}

bool JsonObject::Grow(index_t aNeeded)
{
	if (mCount + aNeeded <= mCapacity)
		return true;
	index_t want = mCapacity ? mCapacity * 2 : 8;
	while (want < mCount + aNeeded)
		want *= 2;
	Slot *bigger = (Slot *)realloc(mSlot, want * sizeof(Slot));
	if (!bigger)
		return false;
	mSlot = bigger;
	mCapacity = want;
	return true;
}

bool JsonObject::Append(LPCTSTR aKey, UINT32 aHash, ExprTokenType &aValue, JsonTag aTag)
{
	if (!Grow(1))
		return false;
	Slot &slot = mSlot[mCount];
	if (!(slot.key = _tcsdup(aKey)))
		return false;
	slot.hash = aHash;
	slot.tag = aTag;
	slot.value.Minit();
	if (!slot.value.Assign(aValue))
	{
		free(slot.key);
		return false;
	}
	++mCount;
	if (mIndex)
	{
		if (mCount * 2 > mIndexCap)
			RebuildIndex();
		else
		{
			index_t at = slot.hash & (mIndexCap - 1);
			while (mIndex[at])
				at = (at + 1) & (mIndexCap - 1);
			mIndex[at] = mCount;   // slot + 1
		}
	}
	else if (mCount >= JSON_INDEX_MIN)
		RebuildIndex();
	return true;
}

bool JsonObject::SetItem(LPCTSTR aKey, ExprTokenType &aValue, JsonTag aTag)
{
	UINT32 hash = HashKey(aKey);
	if (Slot *slot = Find(aKey, hash))
	{
		slot->tag = aTag;
		return slot->value.Assign(aValue);
	}
	return Append(aKey, hash, aValue, aTag);
}

bool JsonObject::GetItem(LPCTSTR aKey, ExprTokenType &aToken) const
{
	Slot *slot = Find(aKey);
	if (!slot)
		return false;
	slot->value.ToToken(aToken);
	return true;
}

bool JsonObject::DeleteItem(LPCTSTR aKey, ResultToken *aRetVal)
{
	Slot *slot = Find(aKey);
	if (!slot)
		return false;
	// Detach before releasing a script object, whose __Delete may re-enter us.
	auto removed = (Slot *)_alloca(sizeof(Slot));
	memcpy(removed, slot, sizeof(Slot));
	index_t at = (index_t)(slot - mSlot);
	memmove(mSlot + at, mSlot + at + 1, (mCount - at - 1) * sizeof(Slot));
	--mCount;
	RebuildIndex();   // every slot after `at` moved
	if (aRetVal)
		removed->value.ReturnMove(*aRetVal);
	removed->value.Free(); // ReturnMove copies strings; their storage still needs release.
	free(removed->key);
	return true;
}

void JsonObject::ClearItems()
{
	Slot *slots = mSlot;
	index_t count = mCount;
	mSlot = nullptr;
	mCount = mCapacity = 0;
	DropIndex();
	// Callbacks observe the cleared container and may populate its new storage.
	for (index_t k = 0; k < count; ++k)
	{
		free(slots[k].key);
		slots[k].value.Free();
	}
	free(slots);
}

FResult JsonObject::get_Count(UINT &aRetVal)
{
	aRetVal = (UINT)mCount;
	return OK;
}

FResult JsonObject::Has(ExprTokenType &aKey, BOOL &aRetVal)
{
	JsonKey key;
	FResult result = key.Read(aKey);
	if (result != OK)
		return result;
	aRetVal = HasItem(key.text);
	return OK;
}

FResult JsonObject::get___Item(ExprTokenType &aKey, ResultToken &aRetVal)
{
	return Get(aKey, nullptr, aRetVal);
}

FResult JsonObject::set___Item(ExprTokenType &aValue, ExprTokenType &aKey)
{
	return Set(aKey, aValue);
}

FResult JsonObject::Get(ExprTokenType &aKey, ExprTokenType *aDefault, ResultToken &aRetVal)
{
	JsonKey key;
	FResult result = key.Read(aKey);
	if (result != OK)
		return result;
	ExprTokenType t;
	if (GetItem(key.text, t))
	{
		aRetVal.CopyValueFrom(t);
		if (aRetVal.symbol == SYM_OBJECT)
			aRetVal.object->AddRef();
		return OK;
	}
	if (aDefault)
	{
		aRetVal.CopyValueFrom(*aDefault);
		if (aRetVal.symbol == SYM_OBJECT)
			aRetVal.object->AddRef();
		return OK;
	}
	return FError(ERR_ITEM_UNSET, key.text, ErrorPrototype::UnsetItem);
}

FResult JsonObject::Set(ExprTokenType &aKey, ExprTokenType &aValue)
{
	JsonKey key;
	FResult result = key.Read(aKey);
	if (result != OK)
		return result;
	JsonTag tag = aValue.symbol == SYM_OBJECT ? TagOfSingleton(aValue.object) : JTAG_NONE;
	return SetItem(key.text, aValue, tag) ? OK : FR_E_OUTOFMEM;
}

FResult JsonObject::Delete(ExprTokenType &aKey, ResultToken &aRetVal)
{
	JsonKey key;
	FResult result = key.Read(aKey);
	if (result != OK)
		return result;
	if (!DeleteItem(key.text, &aRetVal))
		return FError(ERR_ITEM_UNSET, key.text, ErrorPrototype::UnsetItem);
	return OK;
}

FResult JsonObject::Clear()
{
	ClearItems();
	return OK;
}

FResult JsonObject::Clone(IObject *&aRetVal)
{
	auto copy = JsonObject::Create();
	if (!copy)
		return FR_E_OUTOFMEM;
	if (!copy->Grow(mCount))
	{
		copy->Release();
		return FR_E_OUTOFMEM;
	}
	for (index_t k = 0; k < mCount; ++k)
	{
		ExprTokenType t;
		mSlot[k].value.ToToken(t);
		if (!copy->Append(mSlot[k].key, mSlot[k].hash, t, mSlot[k].tag))
		{
			copy->Release();
			return FR_E_OUTOFMEM;
		}
	}
	aRetVal = copy;
	return OK;
}

FResult JsonObject::get_Keys(IObject *&aRetVal)
{
	auto arr = Array::Create();
	if (!arr)
		return FR_E_OUTOFMEM;
	for (index_t k = 0; k < mCount; ++k)
		if (!arr->Append(mSlot[k].key))
		{
			arr->Release();
			return FR_E_OUTOFMEM;
		}
	aRetVal = arr;
	return OK;
}

FResult JsonObject::get_Values(IObject *&aRetVal)
{
	auto arr = Array::Create();
	if (!arr)
		return FR_E_OUTOFMEM;
	for (index_t k = 0; k < mCount; ++k)
	{
		ExprTokenType t;
		mSlot[k].value.ToToken(t);
		if (!arr->Append(t))
		{
			arr->Release();
			return FR_E_OUTOFMEM;
		}
	}
	aRetVal = arr;
	return OK;
}

// __Enum yields key/value pairs in document order — the whole point of the type.
class JsonObjectEnum : public EnumBase
{
	JsonObject *mObj;
	index_t mIndex = 0;

public:
	JsonObjectEnum(JsonObject *aObj) : mObj(aObj) { aObj->AddRef(); }
	~JsonObjectEnum() { mObj->Release(); }

	ResultType Next(Var *aKey, Var *aVal) override
	{
		if (mIndex >= mObj->Count())
			return CONDITION_FALSE;
		if (aKey)
			aKey->Assign(const_cast<LPTSTR>(mObj->KeyAt(mIndex)));
		if (aVal)
		{
			ExprTokenType t;
			mObj->ValueAt(mIndex, t);
			aVal->Assign(t);
		}
		++mIndex;
		return CONDITION_TRUE;
	}
};

FResult JsonObject::__Enum(optl<int> aVarCount, IObject *&aRetVal)
{
	aRetVal = new JsonObjectEnum(this);
	return aRetVal ? OK : FR_E_OUTOFMEM;
}

ObjectMemberMd JsonObject::sMembers[] =
{
	md_member(JsonObject, __Enum, CALL, (In_Opt, Int32, VarCount), (Ret, Object, RetVal)),
	md_member(JsonObject, __Item, GET, (In, Variant, Key), (Ret, Variant, RetVal)),
	md_member(JsonObject, __Item, SET, (In, Variant, Value), (In, Variant, Key)),
	md_member(JsonObject, Clear, CALL, md_arg_none),
	md_member(JsonObject, Clone, CALL, (Ret, Object, RetVal)),
	md_property_get(JsonObject, Count, UInt32),
	md_member(JsonObject, Delete, CALL, (In, Variant, Key), (Ret, Variant, RetVal)),
	md_member(JsonObject, Get, CALL, (In, Variant, Key), (In_Opt, Variant, Default), (Ret, Variant, RetVal)),
	md_member(JsonObject, Has, CALL, (In, Variant, Key), (Ret, Bool32, RetVal)),
	md_property_get(JsonObject, Keys, Object),
	md_member(JsonObject, Set, CALL, (In, Variant, Key), (In, Variant, Value)),
	md_property_get(JsonObject, Values, Object),
};

// ============================================================================
// Parser
// ============================================================================

namespace {

// A parsed value plus its provenance. `owned` is a reference the caller must
// release once the value has been stored (storing AddRefs it).
struct JsonValue
{
	ExprTokenType tok;
	JsonTag tag = JTAG_NONE;
	IObject *owned = nullptr;   // reference to release once stored
	LPTSTR ownedStr = nullptr;  // decoded string buffer to free once copied

	JsonValue() = default;
	JsonValue(const JsonValue &) = delete;
	JsonValue &operator=(const JsonValue &) = delete;
	~JsonValue() { Release(); }

	// Native boolean/null singletons are objects to the engine, but remain
	// JSON scalars. Containers have no keyword provenance tag.
	bool IsScalar() const { return tok.symbol != SYM_OBJECT || tag != JTAG_NONE; }

	void Release()
	{
		if (owned)
			owned->Release();
		owned = nullptr;
		free(ownedStr);
		ownedStr = nullptr;
	}
};

bool ParseValue(JsonScanner &sc, JsonValue &aOut, int aDepth);

// A null output checks the same grammar and length limit for JSON.Validate.
bool ParseNumber(JsonScanner &sc, ExprTokenType *aOut)
{
	size_t start = sc.i;
	bool negative = sc.s[sc.i] == '-';
	if (negative)
		++sc.i;
	size_t digits = sc.i;
	if (sc.i >= sc.n || sc.s[sc.i] < '0' || sc.s[sc.i] > '9')
		return sc.FailChar(_T("BadNumber"), _T("Expected a digit"));
	// Leading zeros are invalid JSON: 0 may only be followed by . e E or a delimiter.
	if (sc.s[sc.i] == '0')
		++sc.i;
	else
		while (sc.i < sc.n && sc.s[sc.i] >= '0' && sc.s[sc.i] <= '9')
			++sc.i;
	bool isFloat = false;
	if (sc.i < sc.n && sc.s[sc.i] == '.')
	{
		isFloat = true;
		++sc.i;
		if (sc.i >= sc.n || sc.s[sc.i] < '0' || sc.s[sc.i] > '9')
			return sc.FailChar(_T("BadNumber"), _T("Expected a digit after the decimal point"));
		while (sc.i < sc.n && sc.s[sc.i] >= '0' && sc.s[sc.i] <= '9')
			++sc.i;
	}
	if (sc.i < sc.n && (sc.s[sc.i] == 'e' || sc.s[sc.i] == 'E'))
	{
		isFloat = true;
		++sc.i;
		if (sc.i < sc.n && (sc.s[sc.i] == '+' || sc.s[sc.i] == '-'))
			++sc.i;
		if (sc.i >= sc.n || sc.s[sc.i] < '0' || sc.s[sc.i] > '9')
			return sc.FailChar(_T("BadNumber"), _T("Expected a digit in the exponent"));
		while (sc.i < sc.n && sc.s[sc.i] >= '0' && sc.s[sc.i] <= '9')
			++sc.i;
	}

	TCHAR lex[400];
	size_t len = sc.i - start;
	if (len >= _countof(lex))
		return sc.Fail(_T("BadNumber"), _T("Number literal is too long"));
	if (!aOut && !sc.opt.strictNumberRange)
		return true;

	// All 19-digit magnitudes fit in UINT64. With leading zeros excluded,
	// a longer integer must use the same double fallback as an overflow.
	if (!isFloat && sc.i - digits <= 19)
	{
		UINT64 magnitude = 0;
		for (size_t k = digits; k < sc.i; ++k)
			magnitude = magnitude * 10 + (sc.s[k] - '0');
		if (magnitude <= LLONG_MAX)
		{
			if (aOut)
				aOut->SetValue(negative ? -(__int64)magnitude : (__int64)magnitude);
			return true;
		}
		if (negative && magnitude == (1ULL << 63))
		{
			if (aOut)
				aOut->SetValue(LLONG_MIN);
			return true;
		}
	}
	tmemcpy(lex, sc.s + start, len);
	lex[len] = '\0';
	double value = _tcstod(lex, nullptr);
	if (sc.opt.strictNumberRange)
	{
		bool outOfRange = value == HUGE_VAL || value == -HUGE_VAL;
		if (value == 0)
			for (LPCTSTR p = lex; *p && *p != 'e' && *p != 'E'; ++p)
				if (*p >= '1' && *p <= '9')
				{
					outOfRange = true;
					break;
				}
		if (outOfRange)
		{
			sc.rejectedTopNumber = start == sc.topPos;
			if (sc.rejectedTopNumber)
				return sc.FailAtTop(_T("NumberOutOfRange"), _T("Number overflows or underflows floating-point range"));
			sc.i = start;
			return sc.Fail(_T("NumberOutOfRange"), _T("Number overflows or underflows floating-point range"));
		}
	}
	if (aOut)
		aOut->SetValue(value);
	return true;
}

bool ParseKeyword(JsonScanner &sc, JsonValue *aOut)
{
	static const struct { LPCTSTR word; size_t len; JsonTag tag; } kw[] = {
		{ _T("true"),  4, JTAG_TRUE  },
		{ _T("false"), 5, JTAG_FALSE },
		{ _T("null"),  4, JTAG_NULL  },
	};
	for (auto &k : kw)
	{
		if (sc.s[sc.i] == k.word[0] && sc.n - sc.i >= k.len && !_tcsncmp(sc.s + sc.i, k.word, k.len))
		{
			sc.i += k.len;
			if (!aOut)
				return true;
			aOut->tag = k.tag;
			if (k.tag == JTAG_NULL)
			{
				if (sc.opt.nulls == JNULL_NATIVE)
				{
					g_JsonNull->AddRef();
					aOut->tok.SetValue(g_JsonNull);
					aOut->owned = g_JsonNull;
				}
				else
					aOut->tok.SetValue(_T(""), 0);
			}
			else if (sc.opt.booleans == JBOOL_NATIVE)
			{
				Object *v = (k.tag == JTAG_TRUE) ? g_JsonTrue : g_JsonFalse;
				v->AddRef();
				aOut->tok.SetValue(v);
				aOut->owned = v;
			}
			else
				aOut->tok.SetValue((__int64)(k.tag == JTAG_TRUE ? 1 : 0));
			return true;
		}
	}
	return sc.FailChar(_T("UnexpectedChar"), _T("Expected a value"));
}

bool ParseObject(JsonScanner &sc, JsonValue &aOut, int aDepth)
{
	++sc.i; // '{'
	// Container:"Map" trades the tag (and therefore exact true/false/null
	// round-tripping) for drop-in compatibility with code that tests `is Map`.
	bool asMap = sc.opt.container == JCON_MAP;
	JsonObject *obj = nullptr;
	Map *map = nullptr;
	if (asMap)
	{
		if (!(map = Map::Create()))
			return sc.Fail(_T("OutOfMemory"), _T("Out of memory"));
		aOut.tok.SetValue(map);
		aOut.owned = map;
	}
	else
	{
		if (!(obj = JsonObject::Create()))
			return sc.Fail(_T("OutOfMemory"), _T("Out of memory"));
		aOut.tok.SetValue(obj);
		aOut.owned = obj;
	}

	sc.SkipWs();
	if (sc.i < sc.n && sc.s[sc.i] == '}')
	{
		++sc.i;
		return true;
	}
	JsonBuf key;
	for (;;)
	{
		sc.SkipWs();
		if (sc.opt.allowTrailingCommas && sc.i < sc.n && sc.s[sc.i] == '}')
		{
			++sc.i;
			return true;
		}
		if (sc.i >= sc.n || sc.s[sc.i] != '"')
			return sc.FailChar(_T("UnexpectedChar"), _T("Expected a quoted property name"));
		key.len = 0;
		if (!sc.ReadString(&key, true))
			return false;
		key.Terminate();
		if (key.failed)
			return sc.Fail(_T("OutOfMemory"), _T("Out of memory"));
		sc.SkipWs();
		if (sc.i >= sc.n || sc.s[sc.i] != ':')
			return sc.FailChar(_T("UnexpectedChar"), _T("Expected ':' after the property name"));
		++sc.i;

		JsonValue val;
		if (!ParseValue(sc, val, aDepth + 1))
			return false;
		bool stored = asMap ? map->SetItem(key.data, val.tok)
		                    : obj->SetItem(key.data, val.tok, val.tag);
		if (!stored)
			return sc.Fail(_T("OutOfMemory"), _T("Out of memory"));

		sc.SkipWs();
		if (sc.i < sc.n && sc.s[sc.i] == ',')
		{
			++sc.i;
			continue;
		}
		if (sc.i < sc.n && sc.s[sc.i] == '}')
		{
			++sc.i;
			return true;
		}
		return sc.FailChar(_T("UnexpectedChar"), _T("Expected ',' or '}'"));
	}
}

bool ParseArray(JsonScanner &sc, JsonValue &aOut, int aDepth)
{
	++sc.i; // '['
	// Container:"Map" is the "plain AHK types" mode, so its arrays are plain
	// Arrays with no provenance tags — matching its plain Map objects. Only the
	// ordered JsonObject mode gets the tagged JsonArray, where the tags earn
	// their keep by making true/false/null round-trip.
	bool plain = sc.opt.container == JCON_MAP;
	Array *arr = plain ? Array::Create() : JsonArray::Create();
	if (!arr)
		return sc.Fail(_T("OutOfMemory"), _T("Out of memory"));
	aOut.tok.SetValue(arr);
	aOut.owned = arr;

	sc.SkipWs();
	if (sc.i < sc.n && sc.s[sc.i] == ']')
	{
		++sc.i;
		return true;
	}
	for (;;)
	{
		sc.SkipWs();
		if (sc.opt.allowTrailingCommas && sc.i < sc.n && sc.s[sc.i] == ']')
		{
			++sc.i;
			return true;
		}
		JsonValue val;
		if (!ParseValue(sc, val, aDepth + 1))
			return false;
		bool stored = plain ? arr->Append(val.tok)
		                    : ((JsonArray *)arr)->AppendTagged(val.tok, val.tag);
		if (!stored)
			return sc.Fail(_T("OutOfMemory"), _T("Out of memory"));

		sc.SkipWs();
		if (sc.i < sc.n && sc.s[sc.i] == ',')
		{
			++sc.i;
			continue;
		}
		if (sc.i < sc.n && sc.s[sc.i] == ']')
		{
			++sc.i;
			return true;
		}
		return sc.FailChar(_T("UnexpectedChar"), _T("Expected ',' or ']'"));
	}
}

bool ParseValue(JsonScanner &sc, JsonValue &aOut, int aDepth)
{
	sc.SkipWs();
	if (sc.failed)
		return false;
	if (sc.i >= sc.n)
		return sc.Fail(_T("UnexpectedEnd"), _T("Unexpected end of JSON input"));
	if (!aDepth)
		sc.MarkTop();

	TCHAR c = sc.s[sc.i];
	// MaxDepth counts containers, as the writer's Enter does: a container at aDepth
	// is level aDepth + 1, so whatever parses under a MaxDepth also serializes under it.
	if ((c == '{' || c == '[') ? aDepth >= sc.opt.maxDepth : aDepth > sc.opt.maxDepth)
	{
		TCHAR buf[96];
		sntprintf(buf, _countof(buf), _T("Maximum nesting depth of %i exceeded"), sc.opt.maxDepth);
		return sc.Fail(_T("DepthExceeded"), buf);
	}
	if (c == '{')
		return ParseObject(sc, aOut, aDepth);
	if (c == '[')
		return ParseArray(sc, aOut, aDepth);
	if (c == '"')
	{
		JsonBuf &str = sc.valueString;
		str.len = 0;
		if (!sc.ReadString(&str))
			return false;
		str.Terminate();
		if (str.failed)
			return sc.Fail(_T("OutOfMemory"), _T("Out of memory"));
		aOut.tok.SetValue(str.data, str.len);
		if (!aDepth) // A top-level string is returned directly to the caller.
		{
			aOut.ownedStr = str.data;
			str.data = nullptr;
			str.len = str.cap = 0;
		}
		return true;
	}
	if (c == '-' || (c >= '0' && c <= '9'))
		return ParseNumber(sc, &aOut.tok);
	return ParseKeyword(sc, &aOut);
}

// Validate one value without building anything. Mirrors ParseValue's control
// flow exactly and shares its string (ReadString(nullptr)), number and keyword
// grammar, so the two cannot disagree on what is valid — a qa test drives the
// whole JSONTestSuite corpus through both and asserts they always agree.
bool SkipValue(JsonScanner &sc, int aDepth)
{
	sc.SkipWs();
	if (sc.failed)
		return false;
	if (sc.i >= sc.n)
		return sc.Fail(_T("UnexpectedEnd"), _T("Unexpected end of JSON input"));
	if (!aDepth)
		sc.MarkTop();

	TCHAR c = sc.s[sc.i];
	// MaxDepth counts containers, as the writer's Enter does: a container at aDepth
	// is level aDepth + 1, so whatever parses under a MaxDepth also serializes under it.
	if ((c == '{' || c == '[') ? aDepth >= sc.opt.maxDepth : aDepth > sc.opt.maxDepth)
	{
		TCHAR buf[96];
		sntprintf(buf, _countof(buf), _T("Maximum nesting depth of %i exceeded"), sc.opt.maxDepth);
		return sc.Fail(_T("DepthExceeded"), buf);
	}
	if (c == '{')
	{
		++sc.i;
		sc.SkipWs();
		if (sc.i < sc.n && sc.s[sc.i] == '}') { ++sc.i; return true; }
		for (;;)
		{
			sc.SkipWs();
			if (sc.opt.allowTrailingCommas && sc.i < sc.n && sc.s[sc.i] == '}') { ++sc.i; return true; }
			if (sc.i >= sc.n || sc.s[sc.i] != '"')
				return sc.FailChar(_T("UnexpectedChar"), _T("Expected a quoted property name"));
			if (!sc.ReadString(nullptr, true))
				return false;
			sc.SkipWs();
			if (sc.i >= sc.n || sc.s[sc.i] != ':')
				return sc.FailChar(_T("UnexpectedChar"), _T("Expected ':' after the property name"));
			++sc.i;
			if (!SkipValue(sc, aDepth + 1))
				return false;
			sc.SkipWs();
			if (sc.i < sc.n && sc.s[sc.i] == ',') { ++sc.i; continue; }
			if (sc.i < sc.n && sc.s[sc.i] == '}') { ++sc.i; return true; }
			return sc.FailChar(_T("UnexpectedChar"), _T("Expected ',' or '}'"));
		}
	}
	if (c == '[')
	{
		++sc.i;
		sc.SkipWs();
		if (sc.i < sc.n && sc.s[sc.i] == ']') { ++sc.i; return true; }
		for (;;)
		{
			sc.SkipWs();
			if (sc.opt.allowTrailingCommas && sc.i < sc.n && sc.s[sc.i] == ']') { ++sc.i; return true; }
			if (!SkipValue(sc, aDepth + 1))
				return false;
			sc.SkipWs();
			if (sc.i < sc.n && sc.s[sc.i] == ',') { ++sc.i; continue; }
			if (sc.i < sc.n && sc.s[sc.i] == ']') { ++sc.i; return true; }
			return sc.FailChar(_T("UnexpectedChar"), _T("Expected ',' or ']'"));
		}
	}
	if (c == '"')
		return sc.ReadString(nullptr);
	if (c == '-' || (c >= '0' && c <= '9'))
		return ParseNumber(sc, nullptr);
	return ParseKeyword(sc, nullptr);
}

// ============================================================================
// Writer
// ============================================================================

struct JsonWriter
{
	JsonBuf &buf;
	const JsonWriteOpts &opt;
	IObject *stack[JSON_MAX_DEPTH + 1];  // open containers, for cycle detection
	int depth = 0;

	bool failed = false;
	TCHAR errMsg[256] = { 0 };
	LPCTSTR errCode = _T("");

	JsonWriter(JsonBuf &aBuf, const JsonWriteOpts &aOpt) : buf(aBuf), opt(aOpt) {}

	bool Fail(LPCTSTR aCode, LPCTSTR aMsg)
	{
		if (!failed)
		{
			failed = true;
			errCode = aCode;
			sntprintf(errMsg, _countof(errMsg), _T("%s"), aMsg);
		}
		return false;
	}

	void Indent(int aLevel)
	{
		if (!opt.space)
			return;
		buf.Put('\n');
		for (int k = 0; k < aLevel; ++k)
			buf.Put(opt.space);
	}

	bool Enter(IObject *aObj)
	{
		if (depth >= opt.maxDepth)
		{
			TCHAR m[96];
			sntprintf(m, _countof(m), _T("Maximum nesting depth of %i exceeded"), opt.maxDepth);
			return Fail(_T("DepthExceeded"), m);
		}
		for (int k = 0; k < depth; ++k)
			if (stack[k] == aObj)
				return Fail(_T("CircularReference"), _T("Value contains a circular reference"));
		stack[depth++] = aObj;
		return true;
	}
	void Leave() { --depth; }

	bool WriteValue(ExprTokenType &aTokIn, JsonTag aTag);
	bool WriteObject(JsonObject *aObj);
	bool WriteArray(Array *aArr);
	bool WriteMap(Map *aMap);
	bool WritePlainObject(Object *aObj);
};

bool JsonWriter::WriteObject(JsonObject *aObj)
{
	if (!Enter(aObj))
		return false;
	buf.Put('{');
	Object::index_t count = aObj->Count();
	for (Object::index_t k = 0; k < count; ++k)
	{
		if (k)
			buf.Put(',');
		Indent(depth);
		LPCTSTR key = aObj->KeyAt(k);
		WriteQuoted(buf, key, _tcslen(key), opt);
		buf.Put(':');
		if (opt.space)
			buf.Put(' ');
		ExprTokenType t;
		aObj->ValueAt(k, t);
		if (!WriteValue(t, aObj->TagAt(k)))
			return false;
	}
	if (count)
		Indent(depth - 1);
	buf.Put('}');
	Leave();
	return true;
}

bool JsonWriter::WriteArray(Array *aArr)
{
	if (!Enter(aArr))
		return false;
	auto tagged = dynamic_cast<JsonArray *>(aArr);
	buf.Put('[');
	Object::index_t count = aArr->Length();
	for (Object::index_t k = 0; k < count; ++k)
	{
		if (k)
			buf.Put(',');
		Indent(depth);
		ExprTokenType t;
		if (!aArr->ItemToToken(k, t))
		{
			// A hole in a sparse array has no JSON equivalent; null keeps the
			// positions of the remaining elements correct.
			buf.Put(_T("null"));
			continue;
		}
		if (!WriteValue(t, tagged ? tagged->TagAt(k) : JTAG_NONE))
			return false;
	}
	if (count)
		Indent(depth - 1);
	buf.Put(']');
	Leave();
	return true;
}

bool JsonWriter::WriteMap(Map *aMap)
{
	if (!Enter(aMap))
		return false;
	buf.Put('{');
	Object::index_t count = aMap->ItemCount();
	Object::index_t written = 0;
	for (Object::index_t k = 0; k < count; ++k)
	{
		ExprTokenType key, val;
		if (!aMap->ItemAt(k, key, val))
			continue;
		if (key.symbol != SYM_STRING)
			return Fail(_T("UnsupportedType"), _T("A Map with non-string keys cannot be represented as JSON"));
		if (written++)
			buf.Put(',');
		Indent(depth);
		WriteQuoted(buf, key.marker, _tcslen(key.marker), opt);
		buf.Put(':');
		if (opt.space)
			buf.Put(' ');
		if (!WriteValue(val, JTAG_NONE))
			return false;
	}
	if (written)
		Indent(depth - 1);
	buf.Put('}');
	Leave();
	return true;
}

// A plain object literal ({a: 1}) is what an AHK user reaches for first, so it
// has to serialize. Own value properties only — see Object::OwnPropAt. Note the
// engine keeps fields sorted case-insensitively, so unlike JSON.Object these
// keys come out ordered, not in definition order.
bool JsonWriter::WritePlainObject(Object *aObj)
{
	if (!Enter(aObj))
		return false;
	buf.Put('{');
	Object::index_t count = aObj->OwnPropCount();
	Object::index_t written = 0;
	for (Object::index_t k = 0; k < count; ++k)
	{
		LPCTSTR name = nullptr;
		ExprTokenType val;
		if (!aObj->OwnPropAt(k, name, val))
			continue;   // dynamic/typed property: never invoke script to serialize
		if (written++)
			buf.Put(',');
		Indent(depth);
		WriteQuoted(buf, name, _tcslen(name), opt);
		buf.Put(':');
		if (opt.space)
			buf.Put(' ');
		if (!WriteValue(val, JTAG_NONE))
			return false;
	}
	if (written)
		Indent(depth - 1);
	buf.Put('}');
	Leave();
	return true;
}

bool JsonWriter::WriteValue(ExprTokenType &aTokIn, JsonTag aTag)
{
	// An argument passed as a variable arrives as SYM_VAR; resolve it to the
	// value it holds before dispatching on the symbol.
	ExprTokenType deref;
	if (aTokIn.symbol == SYM_VAR)
	{
		aTokIn.var->ToToken(deref);
		if (aTag == JTAG_NONE && deref.symbol == SYM_OBJECT)
			aTag = TagOfSingleton(deref.object);
	}
	ExprTokenType &aTok = (aTokIn.symbol == SYM_VAR) ? deref : aTokIn;

	// The container's tag wins: it records what the value was in the source
	// document, which is what makes parse -> modify -> stringify lossless.
	switch (aTag)
	{
	case JTAG_TRUE:  buf.Put(_T("true"));  return true;
	case JTAG_FALSE: buf.Put(_T("false")); return true;
	case JTAG_NULL:  buf.Put(_T("null"));  return true;
	default: break;
	}

	switch (aTok.symbol)
	{
	case SYM_INTEGER:
	{
		TCHAR num[32];
		ITOA64(aTok.value_int64, num);
		buf.Put(num);
		return true;
	}
	case SYM_FLOAT:
		FormatDouble(buf, aTok.value_double);
		return true;
	case SYM_STRING:
		WriteQuoted(buf, aTok.marker, aTok.marker_length == -1 ? _tcslen(aTok.marker) : aTok.marker_length, opt);
		return true;
	case SYM_OBJECT:
	{
		IObject *obj = aTok.object;
		if (JsonTag t = TagOfSingleton(obj))
			return WriteValue(aTok, t);
		if (auto jo = dynamic_cast<JsonObject *>(obj))
			return WriteObject(jo);
		if (auto arr = dynamic_cast<Array *>(obj))
			return WriteArray(arr);
		if (auto map = dynamic_cast<Map *>(obj))
			return WriteMap(map);
		// A property bag, but only for things that actually are one. Func and
		// friends derive from Object too, and serializing a function as {} —
		// or a Buffer as {} because it exposes no value properties — would be
		// silently wrong, so those fall through to the error below.
		auto plain = dynamic_cast<Object *>(obj);
		if (plain && !dynamic_cast<Func *>(obj)
			&& (plain->OwnPropCount() || plain->Base() == Object::sPrototype))
			return WritePlainObject(plain);
		TCHAR m[128];
		sntprintf(m, _countof(m), _T("Value of type '%s' cannot be represented as JSON"), TokenTypeString(aTok));
		return Fail(_T("UnsupportedType"), m);
	}
	default:
		// SYM_MISSING and friends: an unset value has no JSON form.
		buf.Put(_T("null"));
		return true;
	}
}

// ---------------------------------------------------------------------------
// Option parsing (an options object is accepted on both entry points)
// ---------------------------------------------------------------------------

bool OptBool(Object *aOpts, LPTSTR aName, bool aDefault)
{
	ExprTokenType t;
	if (!aOpts || !aOpts->GetOwnProp(t, aName))
		return aDefault;
	return TokenToBOOL(t) != 0;
}

int OptInt(Object *aOpts, LPTSTR aName, int aDefault)
{
	ExprTokenType t;
	if (!aOpts || !aOpts->GetOwnProp(t, aName))
		return aDefault;
	return (int)TokenToInt64(t);
}

bool OptStrIs(Object *aOpts, LPTSTR aName, LPCTSTR aWanted)
{
	ExprTokenType t;
	if (!aOpts || !aOpts->GetOwnProp(t, aName) || t.symbol != SYM_STRING)
		return false;
	return !_tcsicmp(t.marker, aWanted);
}

int ClampDepth(int aDepth)
{
	if (aDepth < 1) return 1;
	if (aDepth > JSON_MAX_DEPTH) return JSON_MAX_DEPTH;
	return aDepth;
}

// Raises the parse/stringify failure as a JSONError (a ValueError subclass, so
// code already catching ValueError keeps working) carrying the position inline.
FResult ThrowJsonError(LPCTSTR aCode, LPCTSTR aMsg, int aLine, int aCol, size_t aPos)
{
	TCHAR full[420];
	if (aLine > 0)
		sntprintf(full, _countof(full), _T("%s (line %i, col %i, pos %Iu) [%s]")
			, aMsg, aLine, aCol, (size_t)(aPos + 1), aCode);
	else
		sntprintf(full, _countof(full), _T("%s [%s]"), aMsg, aCode);
	return FError(full, nullptr, ErrorPrototype::Json);
}

// Collects the options object from the trailing parameters.
//
// Every rejection here was previously a SILENT wrong result: a Map read as
// options yielded an empty option set (its items are not own properties), and a
// second object simply overwrote the first. Callables are skipped rather than
// rejected because those slots are reserved for Reviver/Replacer, so claiming
// them later cannot change the meaning of a call that works today.
FResult GatherOptions(ExprTokenType *aParam[], int aParamCount, int aFirst, Object *&aOpts)
{
	aOpts = nullptr;
	for (int k = aFirst; k < aParamCount; ++k)
	{
		IObject *o = TokenToObject(*aParam[k]);
		if (!o || dynamic_cast<Func *>(o))
			continue;
		if (dynamic_cast<Map *>(o))
			return FError(_T("Options must be an object literal such as {MaxDepth: 5}; a Map is not read as options.")
				, nullptr, ErrorPrototype::Json);
		auto obj = dynamic_cast<Object *>(o);
		if (!obj)
			continue;
		if (aOpts)
			return FError(_T("More than one options object was passed."), nullptr, ErrorPrototype::Json);
		aOpts = obj;
	}
	return OK;
}

} // anonymous namespace

// ============================================================================
// Script-visible entry points
// ============================================================================

// JSON.Parse(Text, Reviver?, Options?)  — Reviver is reserved; passing a Map/
// Object there is read as Options so thqby-shaped calls keep working.
// Fills parse options from an options object (nullptr = all defaults).
void FillParseOpts(Object *opts, JsonParseOpts &po)
{
	po.container = OptStrIs(opts, _T("Container"), _T("Map")) ? JCON_MAP : JCON_JSONOBJECT;
	po.booleans = OptStrIs(opts, _T("Booleans"), _T("native")) ? JBOOL_NATIVE : JBOOL_INTEGER;
	po.nulls = OptStrIs(opts, _T("Null"), _T("native")) ? JNULL_NATIVE : JNULL_EMPTY;
	po.maxDepth = ClampDepth(OptInt(opts, _T("MaxDepth"), JSON_DEFAULT_DEPTH));
	po.allowComments = OptBool(opts, _T("AllowComments"), false);
	po.allowTrailingCommas = OptBool(opts, _T("AllowTrailingCommas"), false);
	po.allowTopLevelScalar = OptBool(opts, _T("AllowTopLevelScalar"), true);
	po.strictNumberRange = OptBool(opts, _T("StrictNumberRange"), false);
}

// Moves a freshly parsed value into the BIF result token: an object's reference
// is handed over with an AddRef, and a decoded string's heap buffer is donated
// rather than copied again. Leaves val holding nothing that still needs freeing.
void EmitJsonValue(ResultToken &aResultToken, JsonValue &val)
{
	aResultToken.CopyValueFrom(val.tok);
	if (aResultToken.symbol == SYM_OBJECT)
		aResultToken.object->AddRef();
	else if (aResultToken.symbol == SYM_STRING && val.ownedStr)
	{
		aResultToken.mem_to_free = val.ownedStr;
		aResultToken.marker = val.ownedStr;
		val.ownedStr = nullptr;
	}
	val.Release();
}

// The shared body of every whole-document parse (string, Buffer, or file): scan
// one value, reject trailing content, enforce the top-level-scalar option, and
// emit. text/len is borrowed — the caller owns it and frees it after we return.
void ParseCore(LPTSTR text, size_t len, const JsonParseOpts &po, ResultToken &aResultToken)
{
	// A UTF-8 BOM survives into U+FEFF; skip it silently, as every caller wants.
	if (len && text[0] == 0xFEFF)
	{
		++text;
		--len;
	}
	JsonScanner sc(text, len, po);
	JsonValue val;
	if (!ParseValue(sc, val, 0))
	{
		val.Release();
		aResultToken.SetExitResult(ThrowJsonError(sc.errCode, sc.errMsg, sc.errLine, sc.errCol, sc.errPos) == OK ? OK : FAIL);
		return;
	}
	sc.SkipWs();
	if (sc.failed || sc.i < sc.n)
	{
		val.Release();
		sc.Fail(_T("TrailingContent"), _T("Unexpected content after the JSON value"));
		aResultToken.SetExitResult(ThrowJsonError(sc.errCode, sc.errMsg, sc.errLine, sc.errCol, sc.errPos) == OK ? OK : FAIL);
		return;
	}
	if (!po.allowTopLevelScalar && val.IsScalar())
	{
		val.Release();
		sc.FailAtTop(_T("UnexpectedChar"), _T("Expected an object or array at the top level"));
		aResultToken.SetExitResult(ThrowJsonError(sc.errCode, sc.errMsg, sc.errLine, sc.errCol, sc.errPos) == OK ? OK : FAIL);
		return;
	}
	EmitJsonValue(aResultToken, val);
}

// Decode raw bytes to a fresh UTF-16 buffer (caller frees). BOM sniffed:
// EF BB BF => UTF-8, FF FE => UTF-16LE, FE FF => UTF-16BE; otherwise the
// Encoding option, defaulting to UTF-8. This is the path that sees invalid
// bytes verbatim, where FileRead's decode would have replaced them with U+FFFD
// before the parser ever ran — so a Buffer/file parse renders a true verdict.
// Returns nullptr on conversion failure (aErr set) or allocation failure.
LPTSTR BytesToWide(const char *bytes, size_t nbytes, LPCTSTR aEncoding, size_t &aOutLen, LPCTSTR &aErr)
{
	aErr = nullptr;
	// Bound before the (int) cast into MultiByteToWideChar can wrap negative.
	if (nbytes > 0x7FFFFFF0)
	{
		aErr = _T("Input is too large to decode");
		return nullptr;
	}
	UINT cp = CP_UTF8;
	bool utf16le = false, utf16be = false;
	if (nbytes >= 3 && (unsigned char)bytes[0] == 0xEF && (unsigned char)bytes[1] == 0xBB && (unsigned char)bytes[2] == 0xBF)
	{
		bytes += 3; nbytes -= 3; // UTF-8 BOM
	}
	else if (nbytes >= 2 && (unsigned char)bytes[0] == 0xFF && (unsigned char)bytes[1] == 0xFE)
	{
		utf16le = true; bytes += 2; nbytes -= 2;
	}
	else if (nbytes >= 2 && (unsigned char)bytes[0] == 0xFE && (unsigned char)bytes[1] == 0xFF)
	{
		utf16be = true; bytes += 2; nbytes -= 2;
	}
	else if (aEncoding && !_tcsicmp(aEncoding, _T("UTF-16LE")))
		utf16le = true;
	else if (aEncoding && !_tcsicmp(aEncoding, _T("UTF-16BE")))
		utf16be = true;
	else if (aEncoding && *aEncoding)
	{
		// Resolve the rest through the engine's own encoding-name parser, so
		// CPnnn / numeric codepages and UTF-16 work exactly as FileRead's do,
		// and an unrecognized name is a hard error instead of a silent UTF-8
		// fallback that would decode the wrong bytes.
		UINT resolved = Line::ConvertFileEncoding(aEncoding);
		if (resolved == (UINT)-1)
		{
			aErr = _T("Unrecognized encoding name");
			return nullptr;
		}
		resolved &= ~CP_AHKNOBOM;
		if (resolved == 1200)
			utf16le = true;
		else
			cp = resolved;
	}

	if (utf16le || utf16be)
	{
		if (nbytes & 1)
		{
			// An odd byte count is a malformed UTF-16 stream; report it rather
			// than silently dropping the unpaired trailing byte.
			aErr = _T("UTF-16 input has an odd number of bytes");
			return nullptr;
		}
		size_t units = nbytes / 2;
		LPTSTR out = (LPTSTR)malloc((units + 1) * sizeof(TCHAR));
		if (!out) { aErr = _T("Out of memory"); return nullptr; }
		for (size_t k = 0; k < units; ++k)
		{
			unsigned lo = (unsigned char)bytes[2 * k], hi = (unsigned char)bytes[2 * k + 1];
			out[k] = (TCHAR)(utf16le ? (lo | (hi << 8)) : (hi | (lo << 8)));
		}
		out[units] = '\0';
		aOutLen = units;
		return out;
	}
	if (!nbytes)
	{
		LPTSTR out = (LPTSTR)malloc(sizeof(TCHAR));
		if (!out) { aErr = _T("Out of memory"); return nullptr; }
		out[0] = '\0'; aOutLen = 0; return out;
	}
	// MB_ERR_INVALID_CHARS makes invalid input a real error rather than a silent
	// U+FFFD substitution — the whole reason to offer a bytes path.
	int wlen = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes, (int)nbytes, nullptr, 0);
	if (wlen <= 0)
	{
		aErr = _T("Input is not valid for the specified encoding");
		return nullptr;
	}
	LPTSTR out = (LPTSTR)malloc((wlen + 1) * sizeof(TCHAR));
	if (!out) { aErr = _T("Out of memory"); return nullptr; }
	MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes, (int)nbytes, out, wlen);
	out[wlen] = '\0';
	aOutLen = (size_t)wlen;
	return out;
}

// Bytes from a Buffer (or any BufferObject subclass — ClipboardAll, etc.).
// A direct type check, not property duck-typing: Buffer's Ptr/Size are
// prototype getters, not own properties, and a hard cast also guarantees a
// scalar (JSON.Parse(42)) can never be mistaken for a byte source.
bool AsByteSource(IObject *aObj, const char *&aPtr, size_t &aSize)
{
	auto buf = dynamic_cast<BufferObject *>(aObj);
	if (!buf || !buf->Data())
		return false;
	aPtr = (const char *)buf->Data();
	aSize = buf->Size();
	return true;
}

BIF_DECL(JsonClass_Parse)
{
	Object *opts;
	if (GatherOptions(aParam, aParamCount, 2, opts) != OK)
	{
		aResultToken.SetExitResult(FAIL);
		return;
	}
	JsonParseOpts po;
	FillParseOpts(opts, po);

	// A Buffer (or any object with numeric Ptr+Size) parses from its raw bytes,
	// so invalid encoding is seen rather than pre-repaired. A string parses as-is.
	const char *bytes; size_t nbytes;
	if (aParamCount > 1 && AsByteSource(TokenToObject(*aParam[1]), bytes, nbytes))
	{
		LPTSTR enc = opts ? opts->GetOwnPropString(_T("Encoding")) : nullptr;
		size_t wlen; LPCTSTR err;
		LPTSTR text = BytesToWide(bytes, nbytes, enc, wlen, err);
		if (!text)
		{
			aResultToken.SetExitResult(ThrowJsonError(_T("BadEncoding"), err, 0, 0, 0) == OK ? OK : FAIL);
			return;
		}
		ParseCore(text, wlen, po, aResultToken);
		free(text);
		return;
	}

	// Take the length from the token, not _tcslen: an embedded U+0000 is input,
	// and treating it as a terminator silently hid everything after it.
	size_t len = 0;
	LPTSTR text = ParamIndexToString(1, _f_number_buf, &len);
	if (!text)
	{
		text = _T("");
		len = 0;
	}
	ParseCore(text, len, po, aResultToken);
}

// JSON.ParseFile(Path, Options?) — read a file's raw bytes and parse them,
// BOM-sniffing the encoding. Distinct from JSON.Parse(FileRead(path)) in two
// ways: no UTF-8->UTF-16->UTF-8 double conversion, and invalid bytes surface as
// a BadEncoding error instead of being silently replaced with U+FFFD.
BIF_DECL(JsonClass_ParseFile)
{
	LPTSTR path = ParamIndexToString(1, _f_number_buf);
	Object *opts;
	if (GatherOptions(aParam, aParamCount, 2, opts) != OK)
	{
		aResultToken.SetExitResult(FAIL);
		return;
	}
	JsonParseOpts po;
	FillParseOpts(opts, po);

	HANDLE h = CreateFile(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (h == INVALID_HANDLE_VALUE)
	{
		aResultToken.SetExitResult(FError(_T("Could not open the file."), path, ErrorPrototype::OS) == OK ? OK : FAIL);
		return;
	}
	LARGE_INTEGER size;
	if (!GetFileSizeEx(h, &size) || size.QuadPart < 0 || size.QuadPart > 0x7FFFFFF0)
	{
		CloseHandle(h);
		aResultToken.SetExitResult(FError(_T("File is too large to read."), path, ErrorPrototype::Value) == OK ? OK : FAIL);
		return;
	}
	char *bytes = (char *)malloc((size_t)size.QuadPart + 1);
	if (!bytes)
	{
		CloseHandle(h);
		aResultToken.SetExitResult(FR_E_OUTOFMEM == OK ? OK : FAIL);
		return;
	}
	size_t off = 0, total = (size_t)size.QuadPart;
	bool readOk = true;
	while (off < total)
	{
		DWORD want = (DWORD)((total - off > 0x1000000) ? 0x1000000 : total - off), got = 0;
		if (!ReadFile(h, bytes + off, want, &got, nullptr) || got == 0) { readOk = false; break; }
		off += got;
	}
	CloseHandle(h);
	if (!readOk)
	{
		free(bytes);
		aResultToken.SetExitResult(FError(_T("Could not read the file."), path, ErrorPrototype::OS) == OK ? OK : FAIL);
		return;
	}
	size_t wlen; LPCTSTR err;
	LPTSTR text = BytesToWide(bytes, total, opts ? opts->GetOwnPropString(_T("Encoding")) : nullptr, wlen, err);
	free(bytes);
	if (!text)
	{
		aResultToken.SetExitResult(ThrowJsonError(_T("BadEncoding"), err, 0, 0, 0) == OK ? OK : FAIL);
		return;
	}
	ParseCore(text, wlen, po, aResultToken);
	free(text);
}

// JSON.Validate(Text, Options?) -> {Valid, Pos, Line, Col, Code, Message}.
// Non-materializing: it walks the same grammar as Parse (SkipValue, ReadString
// with a null buffer) but allocates no containers or strings, so it is a cheap
// gate on untrusted input. It never throws — the result object carries the
// verdict — matching the "answer valid/invalid without committing to a parse"
// use every AHK library declares and none delivers cheaply.
// Builds the {Valid, Pos, Line, Col, Code, Message} result. On failure the
// position fields come from the scanner; on a pre-scan failure (bad encoding)
// aErr carries the message and there is no position.
Object *MakeValidateResult(bool aOk, JsonScanner *sc, LPCTSTR aErrCode, LPCTSTR aErrMsg)
{
	auto result = Object::Create();
	if (!result)
		return nullptr;
	result->SetOwnProp(_T("Valid"), (__int64)(aOk ? 1 : 0));
	if (aOk)
	{
		result->SetOwnProp(_T("Pos"), (__int64)0);
		result->SetOwnProp(_T("Line"), (__int64)0);
		result->SetOwnProp(_T("Col"), (__int64)0);
		result->SetOwnProp(_T("Code"), _T(""));
		result->SetOwnProp(_T("Message"), _T(""));
	}
	else if (sc)
	{
		result->SetOwnProp(_T("Pos"), (__int64)(sc->errPos + 1));
		result->SetOwnProp(_T("Line"), (__int64)sc->errLine);
		result->SetOwnProp(_T("Col"), (__int64)sc->errCol);
		result->SetOwnProp(_T("Code"), sc->errCode);
		result->SetOwnProp(_T("Message"), sc->errMsg);
	}
	else
	{
		result->SetOwnProp(_T("Pos"), (__int64)0);
		result->SetOwnProp(_T("Line"), (__int64)0);
		result->SetOwnProp(_T("Col"), (__int64)0);
		result->SetOwnProp(_T("Code"), aErrCode);
		result->SetOwnProp(_T("Message"), aErrMsg);
	}
	return result;
}

BIF_DECL(JsonClass_Validate)
{
	Object *opts;
	if (GatherOptions(aParam, aParamCount, 2, opts) != OK)
	{
		aResultToken.SetExitResult(FAIL);
		return;
	}
	JsonParseOpts po;
	FillParseOpts(opts, po);

	// Validate must accept everything Parse accepts as a source, so a Buffer is
	// decoded through the same byte path. A decode failure is Valid=false with a
	// BadEncoding code (Validate never throws), not an exception like Parse's.
	LPTSTR owned = nullptr;
	LPTSTR t; size_t n;
	const char *bytes; size_t nbytes;
	if (aParamCount > 1 && AsByteSource(TokenToObject(*aParam[1]), bytes, nbytes))
	{
		LPCTSTR err;
		owned = BytesToWide(bytes, nbytes, opts ? opts->GetOwnPropString(_T("Encoding")) : nullptr, n, err);
		if (!owned)
		{
			auto res = MakeValidateResult(false, nullptr, _T("BadEncoding"), err);
			if (!res) { aResultToken.SetExitResult(FR_E_OUTOFMEM == OK ? OK : FAIL); return; }
			aResultToken.SetValue(res);
			return;
		}
		t = owned;
	}
	else
	{
		size_t len = 0;
		t = ParamIndexToString(1, _f_number_buf, &len);
		if (!t) { t = _T(""); len = 0; }
		n = len;
	}
	if (n && t[0] == 0xFEFF) { ++t; --n; }

	JsonScanner sc(t, n, po);
	// The top-level char decides scalar-vs-container up front, so the same
	// AllowTopLevelScalar gate ParseCore applies can be enforced here too.
	sc.SkipWs();
	bool topIsScalar = sc.i < sc.n && sc.s[sc.i] != '{' && sc.s[sc.i] != '[';
	bool ok = SkipValue(sc, 0);
	if (ok)
	{
		sc.SkipWs();
		if (sc.failed)
			ok = false;
		else if (sc.i < sc.n)
			sc.Fail(_T("TrailingContent"), _T("Unexpected content after the JSON value")), ok = false;
	}
	if (ok && !po.allowTopLevelScalar && topIsScalar)
		sc.FailAtTop(_T("UnexpectedChar"), _T("Expected an object or array at the top level")), ok = false;

	free(owned);
	auto result = MakeValidateResult(ok, &sc, nullptr, nullptr);
	if (!result) { aResultToken.SetExitResult(FR_E_OUTOFMEM == OK ? OK : FAIL); return; }
	aResultToken.SetValue(result);
}

// ParseAt starts its scanner at Pos with the line count at 1, so recount the
// error's line and column from the start of Text, as Parse would report them.
// Done only on failure, so a loop over a long stream stays linear.
FResult ThrowParseAtError(JsonScanner &sc)
{
	int line = 1;
	size_t lineStart = 0;
	for (size_t k = 0; k < sc.errPos && k < sc.n; ++k)
		if (sc.s[k] == '\n')
			++line, lineStart = k + 1;
	return ThrowJsonError(sc.errCode, sc.errMsg, line, (int)(sc.errPos - lineStart) + 1, sc.errPos);
}

// JSON.ParseAt(Text, &Pos, Options?) — parse ONE value beginning at Pos (1-based),
// advance Pos past it and any trailing whitespace, and return the value. After
// each call Pos sits on the next value or, at end of stream, one past the end —
// so the loop guard is a position check:
//
//   pos := 1
//   while (pos <= StrLen(text)) {
//       rec := JSON.ParseAt(text, &pos)   ; advances pos
//       process(rec)                       ; rec may legitimately be 0/""/false
//   }
//
// A position guard rather than a truthy/IsSet test because a record's value can
// be falsy (0, false→0, null→""), and because a value-returning BIF cannot hand
// back "unset" to an expression without the v2.1 unset-return raising — the same
// reason FileRead needs `?? ""`. Called with only whitespace left it returns
// unset defensively, so the guard is what a caller relies on.
//
// This is the primitive for NDJSON / JSON Lines and concatenated JSON — the wire
// shapes of live connections (newline-delimited JSON-RPC, streamed feeds). Unlike
// Parse it does not reject trailing content; that content is the next record.
BIF_DECL(JsonClass_ParseAt)
{
	size_t len = 0;
	LPTSTR text = ParamIndexToString(1, _f_number_buf, &len);
	if (!text)
	{
		text = _T("");
		len = 0;
	}

	Var *posVar = ParamIndexToOutputVar(2);
	if (!posVar)
	{
		aResultToken.SetExitResult(FError(_T("ParseAt requires a variable reference for Pos, e.g. &pos.")
			, nullptr, ErrorPrototype::Value) == OK ? OK : FAIL);
		return;
	}

	Object *opts;
	if (GatherOptions(aParam, aParamCount, 3, opts) != OK)
	{
		aResultToken.SetExitResult(FAIL);
		return;
	}
	JsonParseOpts po;
	FillParseOpts(opts, po);

	__int64 pos = posVar->ToInt64();
	if (pos < 1)
		pos = 1;

	JsonScanner sc(text, len, po);
	sc.i = (size_t)(pos - 1);
	if (sc.i > sc.n)
		sc.i = sc.n;
	// Skip a leading BOM only at the very start, matching Parse.
	if (sc.i == 0 && sc.n && text[0] == 0xFEFF)
		++sc.i;

	sc.SkipWs();
	if (sc.failed) // an unterminated comment while skipping
	{
		posVar->Assign((__int64)(sc.i + 1));
		aResultToken.SetExitResult(ThrowParseAtError(sc) == OK ? OK : FAIL);
		return;
	}
	if (sc.i >= sc.n)
	{
		// Only whitespace left: end of stream. Park Pos past the end and return
		// unset so `while IsSet(v := JSON.ParseAt(...))` terminates here.
		posVar->Assign((__int64)(sc.n + 1));
		aResultToken.symbol = SYM_MISSING;
		return;
	}

	JsonValue val;
	if (!ParseValue(sc, val, 0))
	{
		val.Release();
		if (sc.rejectedTopNumber)
			sc.SkipWs();
		posVar->Assign((__int64)((sc.rejectedTopNumber ? sc.i : sc.errPos) + 1));
		aResultToken.SetExitResult(ThrowParseAtError(sc) == OK ? OK : FAIL);
		return;
	}
	if (!po.allowTopLevelScalar && val.IsScalar())
	{
		// The scalar itself is well-formed, so move Pos past it as a successful
		// call would; a loop that catches the error then reads the next record.
		val.Release();
		sc.FailAtTop(_T("UnexpectedChar"), _T("Expected an object or array at the top level"));
		sc.SkipWs();
		posVar->Assign((__int64)(sc.i + 1));
		aResultToken.SetExitResult(ThrowParseAtError(sc) == OK ? OK : FAIL);
		return;
	}

	sc.SkipWs(); // position Pos at the next record for the following call
	if (sc.failed)
	{
		posVar->Assign((__int64)(sc.errPos + 1));
		aResultToken.SetExitResult(ThrowParseAtError(sc) == OK ? OK : FAIL);
		return;
	}
	posVar->Assign((__int64)(sc.i + 1));
	EmitJsonValue(aResultToken, val);
}

// JSON.Stringify(Value, Replacer?, Space?, Options?) — Replacer is reserved, so
// thqby's `stringify(obj, expandlevel, space)` puts its space in the same slot.
BIF_DECL(JsonClass_Stringify)
{
	JsonWriteOpts wo;
	TCHAR spaceBuf[64];

	Object *opts;
	if (GatherOptions(aParam, aParamCount, 2, opts) != OK)
	{
		aResultToken.SetExitResult(FAIL);
		return;
	}

	// Space: an integer width or a literal indent string. An object here is the
	// options object (GatherOptions already took it), never an indent.
	if (aParamCount > 3 && !ParamIndexIsOmitted(3) && !TokenToObject(*aParam[3]))
	{
		if (TokenIsNumeric(*aParam[3]))
		{
			int width = (int)ParamIndexToInt64(3);
			if (width > 0)
			{
				if (width > 32) width = 32;
				for (int k = 0; k < width; ++k)
					spaceBuf[k] = ' ';
				spaceBuf[width] = '\0';
				wo.space = spaceBuf;
			}
		}
		else
		{
			LPTSTR s = ParamIndexToString(3, spaceBuf);
			if (s && *s)
				wo.space = s;
		}
	}
	wo.maxDepth = ClampDepth(OptInt(opts, _T("MaxDepth"), JSON_DEFAULT_DEPTH));
	wo.ensureAscii = OptBool(opts, _T("EnsureAscii"), false);
	wo.escapeSlash = OptBool(opts, _T("EscapeSlash"), false);

	JsonBuf buf;
	JsonWriter w(buf, wo);
	JsonTag tag = JTAG_NONE;
	if (aParamCount > 1)
		if (IObject *o = TokenToObject(*aParam[1]))
			tag = TagOfSingleton(o);

	ExprTokenType empty;
	empty.SetValue(_T(""), 0);
	ExprTokenType &val = (aParamCount > 1) ? *aParam[1] : empty;

	if (!w.WriteValue(val, tag))
	{
		aResultToken.SetExitResult(ThrowJsonError(w.errCode, w.errMsg, 0, 0, 0) == OK ? OK : FAIL);
		return;
	}
	buf.Terminate();
	if (buf.failed)
	{
		aResultToken.SetExitResult(FR_E_OUTOFMEM == OK ? OK : FAIL);
		return;
	}
	aResultToken.AcceptMem(buf.data ? buf.data : _tcsdup(_T("")), buf.len);
	buf.data = nullptr;
	buf.len = buf.cap = 0;
}

// ============================================================================
// Registration
// ============================================================================

// Instance factory for the JSON.Object prototype. Recording it on the prototype
// keeps plain Objects off that prototype: Object.Call builds a plain Object for
// any class whose prototype inherited Object's factory, and the JsonObject
// methods then read and write past the end of it. With this factory recorded,
// Object::NewInstance rejects (Object.Call)(JSON), (Object.Call)(Subclass) and
// (Object.Call)({Prototype: JSON.Prototype}) with "Invalid base." JSON.Call
// below replaces the Call that CreateClass defines from it.
static JsonObject *NewJsonObject(void *p)
{
	return ::new (p) JsonObject(); // p was allocated by Object::operator new with the instance's suffix (ee8080f8).
}

// JSON() — JSON is a namespace of static methods. Its Prototype is still the
// JSON.Object prototype, so `v is JSON` identifies a parsed object; JSON.Parse
// is the way to create one.
BIF_DECL(JsonClass_Call)
{
	_f_throw(_T("JSON cannot be constructed. Use JSON.Parse() to create a JSON.Object."), ErrorPrototype::Type);
}

// Getter for JSON.True / JSON.False / JSON.Null; mData holds the singleton.
BIF_DECL(JsonClass_GetSingleton)
{
	auto obj = (Object *)aResultToken.callee_id;
	obj->AddRef();
	aResultToken.SetValue(obj);
}

void DefineJsonClass()
{
	JsonObject::sPrototype = Object::CreatePrototype(_T("JSON.Object"), Object::sPrototype
		, JsonObject::sMembers, _countof(JsonObject::sMembers));

	JsonArray::sPrototype = Object::CreatePrototype(_T("JSON.Array"), Array::sPrototype);

	Object *jsonClass = Object::CreateClass(_T("JSON"), Object::sClass, JsonObject::sPrototype, NewJsonObject);
	if (!jsonClass)
		return;

	jsonClass->DefineMethod(_T("Call"), new BuiltInFunc{ _T("JSON.Call"), JsonClass_Call, 1, 1, true });

	jsonClass->DefineMethod(_T("Parse"), new BuiltInFunc{ _T("JSON.Parse"), JsonClass_Parse, 2, 4 });
	jsonClass->DefineMethod(_T("Stringify"), new BuiltInFunc{ _T("JSON.Stringify"), JsonClass_Stringify, 2, 5 });
	jsonClass->DefineMethod(_T("ParseAt"), new BuiltInFunc{ _T("JSON.ParseAt"), JsonClass_ParseAt, 3, 4 });
	jsonClass->DefineMethod(_T("ParseFile"), new BuiltInFunc{ _T("JSON.ParseFile"), JsonClass_ParseFile, 2, 3 });
	jsonClass->DefineMethod(_T("Validate"), new BuiltInFunc{ _T("JSON.Validate"), JsonClass_Validate, 2, 3 });
	// Aliases: cJson-era code calls Load/Dump, thqby-era code calls parse/stringify
	// (property lookup is case-insensitive, so the lowercase forms already work).
	jsonClass->DefineMethod(_T("Load"), new BuiltInFunc{ _T("JSON.Load"), JsonClass_Parse, 2, 4 });
	jsonClass->DefineMethod(_T("Dump"), new BuiltInFunc{ _T("JSON.Dump"), JsonClass_Stringify, 2, 5 });

	// True / False / Null singletons. Getter-only, so `JSON.True := x` throws
	// rather than replacing the value that the identity tests in Parse and
	// Stringify (g_JsonTrue etc.) compare against.
	g_JsonTrue = Object::Create();
	g_JsonFalse = Object::Create();
	g_JsonNull = Object::Create();
	struct { LPTSTR name; LPCTSTR getter; Object *obj; } singletons[] = {
		{ _T("True"), _T("JSON.True.Get"), g_JsonTrue },
		{ _T("False"), _T("JSON.False.Get"), g_JsonFalse },
		{ _T("Null"), _T("JSON.Null.Get"), g_JsonNull },
	};
	for (auto &s : singletons)
	{
		if (!s.obj)
			continue;
		auto prop = jsonClass->DefineProperty(s.name);
		if (!prop)
			continue;
		prop->NoParamGet = prop->NoParamSet = true; // As a value property: JSON.True[x] indexes the singleton.
		prop->SetGetter(new BuiltInFunc{ s.getter, JsonClass_GetSingleton, 1, 1, false, s.obj });
	}
}
