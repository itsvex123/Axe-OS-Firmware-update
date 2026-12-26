import { Pipe, PipeTransform } from '@angular/core';

@Pipe({
    name: 'ANSI',
    pure: true
})
export class ANSIPipe implements PipeTransform {

  transform(value: string): string {
    return value.replace(/\x1B\[[0-?]*[ -/]*[@-~]/g, '');
  }

}
