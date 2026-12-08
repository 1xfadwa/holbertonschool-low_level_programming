#include <string.h>
#include "hash_tables.h"

/**
 * hash_table_get - retrieves the value of a key
 * @ht: the hash table
 * @key: the key to look for
 *
 * Return: the value, or NULL if the key is not found
 */
char *hash_table_get(const hash_table_t *ht, const char *key)
{
	hash_node_t *node;
	unsigned long int i;

	if (ht == NULL || key == NULL || *key == '\0')
		return (NULL);
	i = key_index((const unsigned char *)key, ht->size);
	for (node = ht->array[i]; node != NULL; node = node->next)
	{
		if (strcmp(node->key, key) == 0)
			return (node->value);
	}
	return (NULL);
}
