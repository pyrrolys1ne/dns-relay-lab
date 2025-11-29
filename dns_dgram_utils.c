#include <arpa/inet.h>
#include <assert.h>
#include <netinet/in.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "dns_relay.h"
#include "dns_dgram_utils.h"

/*
    parse the domain name, type and class from question section of a dns datagram
    input:
        buf: the pointer point to the begin of the dns datagram
    output:
        name: the resolved domain name
        question: other fields except domain name in question section
    note:
        - support both sequences of labels and pointer
        - in this lab, consider that the dns request datagram contains ONLY one entry in question section for convenience.
*/
void parse_question_section(char *name, dns_question_t *question, const unsigned char *buf) {
    /* TODO: implement this function 
    */
    
    // 跳过 DNS 头部，定位到 Question Section 的起始位置
    const unsigned char *p = buf + DNS_HEADER_SIZE;
    int name_idx = 0;

    // 解析域名
    // DNS 域名格式为：[长度][内容][长度][内容]...[0]
    // 或者包含压缩指针：[11xxxxxx][offset]
    while (*p != 0) {
        // 检查是否为压缩指针 (最高两位为 11，即 >= 0xC0)
        if ((*p & 0xC0) == 0xC0) {
            // 获取指针偏移量：((当前字节去除标志位) << 8) | 下一个字节
            int offset = ((*p & 0x3F) << 8) | *(p + 1);
            p = buf + offset; // 跳转到偏移位置继续解析
        } else {
            // 普通 Label 序列
            int len = *p; 
            p++; 

            // 将 Label 内容复制到 name 缓冲区
            for (int i = 0; i < len; i++) {
                name[name_idx++] = *p++;
            }
            // 每个 Label 后添加 '.' 作为分隔符
            name[name_idx++] = '.';
        }
    }

    // 移除末尾多余的 '.' 并添加字符串结束符
    if (name_idx > 0) {
        name[name_idx - 1] = '\0';
    } else {
        name[0] = '\0'; // 处理空域名的情况
    }

    // 确定 Question Section 结尾位置
    // 重新定位 ptr_after_name 到 QNAME 结束后的位置
    const unsigned char *ptr_after_name = buf + DNS_HEADER_SIZE;
    // 遍历 buf 来找到未经跳转的 QNAME 结尾。
    while (*ptr_after_name != 0) {
        if ((*ptr_after_name & 0xC0) == 0xC0) {
            ptr_after_name += 2; // 指针占2字节，直接跳过并结束
            break;
        } else {
            ptr_after_name += (*ptr_after_name) + 1; // 跳过 [len] + [content]
        }
    }
    // 如果循环是因为遇 0 结束的，跳过 0 终止符
    if (*ptr_after_name == 0) {
        ptr_after_name++;
    }

    // 解析 QTYPE 和 QCLASS
    // 使用指针转换定位到 QTYPE/QCLASS
    const dns_question_t *q_ptr = (const dns_question_t *)ptr_after_name;
    question->type = ntohs(q_ptr->type);
    question->cls = ntohs(q_ptr->cls);

    return;
}

/**
    try to find answer to the domain name by reading the local host file
    input:
        name: the domain name try to answer
        question: other fields except domain name in question section
        file_path: the path to the local host file
    output:
        ip: the IP of multiple resource records in string format (eg. "192.168.1.1")
    return:
        0 if no record, positive if any record
    note: supports one IP mapping to multiple domain names per line
*/
int try_answer_local(char ip[MAX_ANSWER_COUNT][MAX_IP_BUFFER_SIZE], const char *name, const char *file_path) {
    /* TODO: implement this function 
    */
    FILE *fp = fopen(file_path, "r");
    if (fp == NULL) {
        perror("Failed to open mappings file");
        return 0;
    }

    char line[1024]; // 假设一行不超过 1024 字符
    int count = 0;

    // 逐行读取文件
    while (fgets(line, sizeof(line), fp)) {
        // 忽略注释行 (#) 和空行
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }

        // 移除行末换行符
        line[strcspn(line, "\r\n")] = 0;

        // 使用 strtok 分割字符串 (空格或制表符)
        // 第一部分是 IP 地址
        char *token = strtok(line, " \t");
        if (token == NULL) continue;

        char current_ip[MAX_IP_BUFFER_SIZE];
        strncpy(current_ip, token, MAX_IP_BUFFER_SIZE - 1);
        current_ip[MAX_IP_BUFFER_SIZE - 1] = '\0';

        // 后续部分是对应的主机名 (aliases)
        while ((token = strtok(NULL, " \t")) != NULL) {
            // 检查当前主机名是否与请求的域名匹配 
            if (strcasecmp(token, name) == 0) {
                // 找到匹配，将 IP 存入结果数组
                if (count < MAX_ANSWER_COUNT) {
                    // 使用 snprintf 代替 strncpy + 手动空终止，避免 Werror=stringop-truncation
                    snprintf(ip[count], MAX_IP_BUFFER_SIZE, "%s", current_ip);
                    count++;
                }
                // 找到后退出当前行的别名检查
                break; 
            }
        }
    }

    fclose(fp);
    return count;
}

/**
    it's more convenient to transform a dns request datagram to a dns response datagram than to construct a new dns response datagram
    input:
        buf: original dns request datagram
        len: original dns request datagram length
        ip: the IP of multiple resource records in string format (eg. "192.168.1.1")
        count: how many IP bind to this domain name
        question: other fields except domain name in question section
    output:
        buf: new dns response datagram
    return:
        length of the new dns response datagram
    note: 
        - do not need domain name, use pointer instead
        - need to support both IPv4 and IPv6
 */
int transform_to_response(unsigned char *buf, int len, const char ip[MAX_ANSWER_COUNT][MAX_IP_BUFFER_SIZE], int count, const dns_question_t *question) {
    /* TODO: implement this function 
    */
    
    (void)question; 

    // 修改 DNS 头部 (Header Section)
    dns_header_t *header = (dns_header_t *)buf;

    // 设置标志位：QR=1 (Response), AA=1 (Authoritative), RA=1 (Recursion Available)
    header->qr = 1;
    header->aa = 1; 
    header->ra = 1;
    header->rcode = 0; // No Error

    // 设置 Answer Count (转换为网络字节序)
    header->ancount = htons(count);
    // NSCOUNT 和 ARCOUNT 在本地应答中通常为 0
    header->nscount = 0;
    header->arcount = 0;
    
    // QDCOUNT 保持原样

    // 移动指针跳过 Header 和 Question Section，找到追加 Answer 的位置
    unsigned char *ptr = buf + len; 

    // 追加 Answer Section
    for (int i = 0; i < count; i++) {
        // 判断 IP 类型 (IPv4 不包含 ':', IPv6 包含 ':')
        if (strchr(ip[i], ':')) {
            // 处理 IPv6 
            dns_answer_v6_t answer;

            // Name: 使用压缩指针 C00C 指向 Question Section 中的 QNAME (偏移量 12)
            answer.name = htons(0xC00C);
            
            answer.type = htons(DNS_TYPE_AAAA);
            answer.cls = htons(DNS_CLASS_IN);
            answer.ttl = htonl(DNS_DEFAULT_TTL);
            answer.len = htons(16); // IPv6 地址长度 16字节

            // 解析 IPv6 字符串到二进制 (16字节)
            unsigned char ipv6_bin[16];
            if (inet_pton(AF_INET6, ip[i], ipv6_bin) != 1) {
                // 如果解析失败，跳过该记录
                continue; 
            }

            // 填充 iph (高64位) 和 ipl (低64位)
            memcpy(&answer.iph, ipv6_bin, 8);
            memcpy(&answer.ipl, ipv6_bin + 8, 8);

            // 将构造好的 Answer 结构体追加到 buffer
            memcpy(ptr, &answer, sizeof(dns_answer_v6_t));
            ptr += sizeof(dns_answer_v6_t);

        } else {
            // 处理 IPv4 
            dns_answer_v4_t answer;

            // Name: 同上，指向 offset 12
            answer.name = htons(0xC00C);
            
            answer.type = htons(DNS_TYPE_A);
            answer.cls = htons(DNS_CLASS_IN);
            answer.ttl = htonl(DNS_DEFAULT_TTL);
            answer.len = htons(4); // IPv4 地址长度 4字节

            // 解析 IPv4 字符串到二进制
            if (inet_pton(AF_INET, ip[i], &answer.ip) != 1) {
                // 如果解析失败，跳过该记录
                continue;
            }
            // inet_pton 返回的 IP 地址已经是网络字节序，无需 htonl

            // 将构造好的 Answer 结构体追加到 buffer
            memcpy(ptr, &answer, sizeof(dns_answer_v4_t));
            ptr += sizeof(dns_answer_v4_t);
        }
    }

    // 计算新的报文总长度
    return ptr - buf;
}