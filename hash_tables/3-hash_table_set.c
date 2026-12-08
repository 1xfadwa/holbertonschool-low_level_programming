#include <stdlib.h>
#include <string.h>
#include "hash_tables.h"

/**
 * hash_table_set - adds or updates an element
 * @ht: the hash table
 * @key: the key, cannot be an empty string
 * @value: the value of the key
 *
 * Return: 1 on success, 0 otherwise
 */
int hash_table_set(hash_table_t *ht, const char *key, const char *value)
{
	hash_node_t *node;
	char *copy;
	unsigned long int i;

	if (ht == NULL || key == NULL || *key == '\0' || value == NULL)
		return (0);
	copy = strdup(value);
	if (copy == NULL)
		return (0);
	i = key_index((const unsigned char *)key, ht->size);
	for (node = ht->array[i]; node != NULL; node = node->next)
	{
		if (strcmp(node->key, key) == 0)
		{
			free(node->value);
			node->value = copy;
			return (1);
		}
	}
	node = malloc(sizeof(hash_node_t));
	if (node == NULL)
	{
		free(copy);
		return (0);
	}
	node->key = strdup(key);
	if (node->key == NULL)
	{
		free(copy);
		free(node);
		return (0);
	}
	node->value = copy;
	node->next = ht->array[i];
	ht->array[i] = node;
	return (1);
}
