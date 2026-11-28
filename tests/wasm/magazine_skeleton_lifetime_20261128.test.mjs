import test from 'node:test';
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
const wall=readFileSync(new URL('../../ui/components/feed/FeedMasonryView.qml',import.meta.url),'utf8');
const placeholder=wall.slice(wall.indexOf('id: visiblePlaceholder'),wall.indexOf('id: cardLoader'));
test('viewport crossings do not cancel or recreate an admitted skeleton',()=>{
    const body=placeholder.match(/function requestIfNeeded\(\) \{([\s\S]*?)\n                \}/);
    assert.ok(body);
    const invoke=new Function('state','renderingController','with(state){'+body[1]+'}');
    const state={needed:false,requested:false};
    invoke(state,undefined);assert.equal(state.requested,false);
    state.needed=true;invoke(state,{shuttingDown:true});assert.equal(state.requested,false);
    invoke(state,{shuttingDown:false});assert.equal(state.requested,true);
    for(const needed of [false,true,false]){
        state.needed=needed;invoke(state,undefined);assert.equal(state.requested,true);
    }
    assert.match(placeholder,/active: requested/);
    assert.doesNotMatch(placeholder,/active:[^\n]*item/);
    assert.match(placeholder,/visible: slot\.intersectsViewport && !slot\.cardReady\s*&& status === Loader\.Ready/);
    assert.match(placeholder,/animate: visiblePlaceholder\.visible && !view\.moving/);
});

test('deferred Loader starts prioritize live viewport identities and yield after a slow activation',()=>{
    const begin=wall.indexOf('        const turnStart = layoutModel.admissionClockMs()');
    const end=wall.indexOf('\n    }\n\n    // A skeleton',begin);
    assert.ok(begin>=0 && end>begin);
    const activate=new Function('layoutModel','slots','view','renderingController','cardStartTimer',wall.slice(begin,end));
    let clock=0, scheduled=0;
    const order=[];
    const make=(sourceIndex,y,cost,retiring=false)=>{
        let admitted=false;
        return {sourceIndex,y,height:100,retiring,
            get admitted(){return admitted},
            set admitted(value){admitted=value; if(value){order.push(sourceIndex);clock+=cost}}};
    };
    const candidates=[make(0,-400,1),make(3,100,1),make(2,20,12),
        make(1,0,1,true),make(4,600,1),make(5,800,1)];
    const slots={count:candidates.length,itemAt:i=>candidates[i]};
    const view={contentY:0,height:300,visible:true,newSlotsPerPass:3,
        retirementTimeBudgetMs:5};
    const cardStartTimer={start:()=>++scheduled};
    const layoutModel={admissionClockMs:()=>clock};
    activate(layoutModel,slots,view,undefined,cardStartTimer);
    assert.deepEqual(order,[2]);
    assert.equal(scheduled,1);
    activate(layoutModel,slots,view,undefined,cardStartTimer);
    assert.deepEqual(order,[2,3,0,4]);
    assert.equal(scheduled,2);
    activate(layoutModel,slots,view,undefined,cardStartTimer);
    assert.deepEqual(order,[2,3,0,4,5]);
    assert.equal(scheduled,2);
    assert.equal(candidates[3].admitted,false);
});
