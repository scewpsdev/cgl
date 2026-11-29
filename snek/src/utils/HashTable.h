#pragma once

#include "Arena.h"

#include <stdint.h>


template<typename T>
struct HashTableEntry
{
	uint64_t key;
	T value;
};

template<typename T>
struct HashTable
{
	HashTableEntry<T>* entries;
	int numEntries;
	int capacity;
	
	Arena* arena;
};


template<typename T>
inline void initHashTable(HashTable<T>* table, Arena* arena, int initialCapacity = 0)
{
	*table = {};
	table->entries = nullptr;
	table->numEntries = 0;
	table->capacity = initialCapacity;
	table->arena = arena;

	if (initialCapacity)
	{
		table->entries = arena->alloc<HashTableEntry<T>>(initialCapacity);
	}
}

template<typename T>
void addEntry(HashTable<T>* table, uint64_t key, T value);

template<typename T>
inline void growHashTable(HashTable<T>* table)
{
	HashTableEntry<T>* oldEntries = table->entries;
	int oldCapacity = table->capacity;

	int newCapacity = table->capacity == 0 ? 8 : table->capacity * 2;
	table->entries = table->arena->alloc<HashTableEntry<T>>(newCapacity);
	table->capacity = newCapacity;

	for (int i = 0; i < oldCapacity; i++)
	{
		addEntry(table, oldEntries[i].key, oldEntries[i].value);
	}
}

template<typename T>
inline void addEntry(HashTable<T>* table, uint64_t key, T value)
{
	if (table->numEntries >= table->capacity)
	{
		growHashTable(table);
	}

	int index = key & (table->capacity - 1);
	for (int i = 0; i < table->capacity; i++)
	{
		int currentIndex = (index + i) % table->capacity;
		HashTableEntry<T>* entry = &table->entries[currentIndex];
		if (!entry->key)
		{
			entry->key = key;
			entry->value = value;
			table->numEntries++;
			return;
		}
		else if (entry->key == key)
		{
			entry->value = value;
			return;
		}
	}
}

template<typename T>
inline T* getEntry(HashTable<T>* table, uint64_t key)
{
	int index = key & (table->capacity - 1);
	for (int i = 0; i < table->capacity; i++)
	{
		int currentIndex = (index + i) % table->capacity;
		HashTableEntry<T>* entry = &table->entries[currentIndex];
		if (!entry->key)
			return nullptr;
		else if (entry->key == key)
			return &entry->value;
	}
	return nullptr;
}
