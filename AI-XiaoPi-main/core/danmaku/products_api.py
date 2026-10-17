"""Loopback-only endpoints for editing and previewing product knowledge."""
import asyncio
import json

from aiohttp import web

from core.danmaku.products import (
    MAX_FILE_BYTES, ProductConflictError, ProductValidationError, extract_product_file,
)


def add_product_routes(app, store):
    async def get_products(request):
        return web.json_response(store.snapshot())

    async def save_products(request):
        if request.content_type != 'application/json':
            return web.json_response({'error': '请使用 JSON 提交商品资料'}, status=415)
        try:
            data = await request.json()
            if not isinstance(data, dict) or not all(key in data for key in ('text', 'revision')):
                raise ProductValidationError('缺少商品文字或资料版本')
            result = await asyncio.to_thread(store.save, data['text'],
                                            data.get('source_name', '页面粘贴'), data['revision'])
            return web.json_response(result)
        except ProductConflictError as error:
            return web.json_response({'error': str(error)}, status=409)
        except (ProductValidationError, json.JSONDecodeError, UnicodeError) as error:
            message = str(error) if isinstance(error, ProductValidationError) else '提交内容不是有效的 JSON'
            return web.json_response({'error': message}, status=400)
        except OSError:
            return web.json_response({'error': '本机保存失败，请检查磁盘空间和文件权限；原资料未更新'}, status=500)

    async def import_products(request):
        if request.content_type != 'multipart/form-data':
            return web.json_response({'error': '请通过文件导入入口上传'}, status=415)
        try:
            reader = await request.multipart()
            payload, filename = None, None
            total = 0
            async for part in reader:
                if part.name != 'file' or not part.filename or payload is not None:
                    raise ProductValidationError('每次请选择一个商品资料文件')
                filename = part.filename
                chunks = bytearray()
                while True:
                    chunk = await part.read_chunk()
                    if not chunk:
                        break
                    total += len(chunk)
                    if total > MAX_FILE_BYTES:
                        raise ProductValidationError('文件不能超过 2 MB，请精简或拆分后重试')
                    chunks.extend(chunk)
                payload = bytes(chunks)
            if payload is None:
                raise ProductValidationError('请选择商品资料文件')
            result = await asyncio.wait_for(
                asyncio.to_thread(extract_product_file, filename, payload), timeout=20)
            result['preview_only'] = True
            return web.json_response(result)
        except ProductValidationError as error:
            return web.json_response({'error': str(error)}, status=400)
        except asyncio.TimeoutError:
            return web.json_response({'error': '文件解析超时，请精简文件或直接粘贴文字'}, status=400)
        except (ValueError, AssertionError, UnicodeError):
            return web.json_response({'error': '上传格式不正确，请重新选择文件'}, status=400)

    app.router.add_get('/api/products', get_products)
    app.router.add_put('/api/products', save_products)
    app.router.add_post('/api/products/import', import_products)
