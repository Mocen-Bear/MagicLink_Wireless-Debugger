import { describe, expect, it } from 'vitest';
import { requestOptions } from '../src/request';

describe('mutation request IDs', () => {
 it('identifies a bodyless DELETE', () => {
  const r=requestOptions('DELETE',undefined,false,'conn',()=> 'id');
  expect(r.headers).toMatchObject({'X-MagicLink-Connection':'conn','X-MagicLink-Request':'id'});
  expect(r.body).toBeUndefined();
 });
 it('uses one ID for header and JSON body', () => {
  let count=0; const r=requestOptions('POST',{value:1},false,'conn',()=>String(++count));
  expect(count).toBe(1); expect(r.headers).toMatchObject({'X-MagicLink-Request':'1'});
  expect(JSON.parse(r.body as string)).toEqual({value:1,request_id:'1'});
 });
 it('identifies binary without altering its body', () => {
  const data=new Uint8Array([1,2]); const r=requestOptions('PUT',data,true,'conn',()=> 'raw-id');
  expect(r.headers).toMatchObject({'X-MagicLink-Request':'raw-id','Content-Type':'application/octet-stream'});
  expect(r.body).toBe(data);
 });
});
